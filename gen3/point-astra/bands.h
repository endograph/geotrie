// Narrow, separated slabs on a single hemisphere. Rotate the XYZ axes so
// a is along the slab, b separates slabs, m has constant sign.
struct Bands {
    struct Record { u32 a,b,id; };
    struct Strip { double b, lo, scale; u32 base, bins, begin, end; };
    vector<Record> records;
    vector<Strip> strips;
    vector<u32> directory;
    vector<unsigned short> route;
    unsigned a,b,m;
    double sign;
    bool active() const { return !route.empty(); }
    size_t bytes() const {
        return records.capacity()*sizeof(Record)+strips.capacity()*sizeof(Strip)
             +directory.capacity()*4+route.capacity()*2;
    }
    static u32 code(double x) { return u32(vcvtnd_s64_f64(x*0x1p37)); }
    static unsigned bucket(double x) { return unsigned((x+1)*2048); }
    bool construct(const Point* p, size_t n) {
#ifdef NO_BANDS
        return false;
#endif
        if (n < 512) return false;
        for (m=0; m<3; ++m) {
            sign = (&p->x)[m] < 0 ? -1 : 1;
            size_t i=0;
            while (i<n && sign*(&p[i].x)[m] >= .65) ++i;
            if (i<n) continue;
            for (int k=1;k<=2;++k) {
                b=(m+k)%3; a=3-m-b;
                if (partition(p,n)) return true;
                records.clear(); strips.clear(); route.clear(); directory.clear();
            }
        }
        *this=Bands{};
        return false;
    }
    bool partition(const Point* p, size_t n) {
        vector<u32> rows(n);
        for (u32 i=0;i<n;++i) rows[i]=i;
        auto at=[&](u32 i,unsigned axis){return (&p[rows[i]].x)[axis];};
        auto sortBy=[&](u32 first,u32 last,unsigned axis){
            std::sort(rows.begin()+first,rows.begin()+last,[&](u32 i,u32 j){
                return (&p[i].x)[axis]<(&p[j].x)[axis];
            });
        };
        sortBy(0,n,b);
        route.assign(4097,0);
        records.reserve(n);
        for (u32 i=0,j;i<n;i=j) {
            j=i+1;
            while (j<n && at(j,b)-at(j-1,b)<.002) ++j;
            double mid=(at(i,b)+at(j-1,b))*.5;
            if (j-i<64 || at(j-1,b)-at(i,b)>.0002) return false;
            sortBy(i,j,a);
            double lo=at(i,a), hi=at(j-1,a);
            if (hi-lo<.001) return false;
            u32 bins=(j-i+3)/4;
            double scale=bins/(hi-lo);
            strips.push_back({mid,lo,scale,u32(directory.size()),bins,i,j});
            for (u32 h=bucket(mid-.0002);h<=bucket(mid+.0002);++h) route[h]=strips.size()-1;
            for (u32 t=i;t<j;++t)
                records.push_back({code(at(t,a)),code(at(t,b)),p[rows[t]].id});
            u32 k=i;
            for (u32 h=0;h<bins;++h) {
                double center=lo+(h+.5)/scale;
                while (k<j && at(k,a)<center) ++k;
                u32 first=std::clamp(k-i,16u,j-i-16)+i-16;
                // For accepted queries |da| <= .0045, |db| <= .0003.
                // |dm| <= (2|da|+2|db|)/1.3 < .0074, so none can wrap.
                double radius=.5/scale+1e-12;
                bool ok=std::max(center-at(first,a),at(first+31,a)-center)+radius<=.0045;
                directory.push_back(ok ? first : ~0u);
            }
        }
        return true;
    }
    ATLAS_INLINE bool query(const Point& q,u32 out[10]) const {
        double x=(&q.x)[a], y=(&q.x)[b], z=(&q.x)[m];
        auto& strip=strips[route[bucket(y)]];
        double pos=(x-strip.lo)*strip.scale;
        if (!(pos>=0 && pos<strip.bins && std::abs(y-strip.b)<=.0002 && sign*z>=.65)) return false;
        u32 start=directory[strip.base+u32(pos)];
        if (start==~0u) return false;
        const Record* r=records.data()+start;
        for (unsigned i=0;i<32;i+=10) __builtin_prefetch(r+i);
        V qa=vdupq_n_u32(code(x)),qb=vdupq_n_u32(code(y));
        float inv=1.f/float(z), half=.5f*0x1p-37f*inv;
        float ax=-float(x)*inv,ay=-float(y)*inv;
        V keys[8],s[3];
        auto delta=[](V p,V q){return vcvtq_f32_s32(vreinterpretq_s32_u32(vsubq_u32(p,q)));};
        float left=0,right=0;
#pragma clang loop unroll(full)
        for (int i=0;i<8;i++) {
            auto v=vld3q_u32(&r[4*i].a);
            auto dx=delta(v.val[0],qa),dy=delta(v.val[1],qb);
            if (!i) left=-dx[0];
            if (i==7) right=dx[3];
            // Recover the missing component from the unit sphere.
            // If t=dz + dz^2/(2z), u=t/(2z), then
            // dz/t = 1-u+2u^2-5u^3+... (in tick units here).
            auto g=vfmaq_f32(vmulq_f32(dx,dx),dy,dy);
            auto t=vfmsq_n_f32(vfmaq_n_f32(dx*ax,dy,ay),g,half);
            auto u=t*half;
            auto dz=vfmaq_f32(t,t*u,vfmaq_f32(vdupq_n_f32(-1),u,vfmaq_n_f32(vdupq_n_f32(2),u,-5)));
            auto d=vfmaq_f32(g,dz,dz);
            V slot={0,1,2,3};
            keys[i]=vorrq_u32(vbicq_u32(vreinterpretq_u32_f32(d),vdupq_n_u32(31)),slot+u32(i*4));
        }
        smallest<8>(keys,s);
        // Outside the window either |db| >= .0018 or |da| is at least
        // the distance to the relevant end. Work in ticks throughout.
        float limit=.00165f*0x1p37f;
        if (start!=strip.begin) limit=std::min(limit,left);
        if (start+32!=strip.end) limit=std::min(limit,right);
        float tenth=vreinterpretq_f32_u32(s[2])[1];
        limit-=16;
        if (limit<=0 || tenth>=limit*limit*.99998f) return false;
        V ok=vdupq_n_u32(~0u);
        alignas(16) u32 order[12];
#pragma clang loop unroll(full)
        for (int i=0;i<3;i++) {
            vst1q_u32(order+4*i,s[i]&31u);
            auto lo=vreinterpretq_f32_u32(s[i]&~31u);
            auto hi=vreinterpretq_f32_u32(vextq_u32(s[i],s[(i+1)%3],1)&~31u);
            // Rounding each difference costs at most one tick per
            // component. Allow 8 ticks of radial separation plus key error.
            auto gap=vfmaq_n_f32(vnegq_f32(lo),hi,.999991f);
            V good=vcgtzq_f32(gap)&vcgtq_f32(gap*gap,hi*256.f);
            if (i==2) good=vcombine_u32(vget_low_u32(good),vdup_n_u32(~0u));
            ok&=good;
        }
#pragma clang loop unroll(full)
        for (int i=0;i<10;++i) out[i]=r[order[i]].id;
        return vminvq_u32(ok)!=0;
    }
};
