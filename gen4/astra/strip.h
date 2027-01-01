// Separated strips. Project onto an equatorial semicircle, look up a window
// and certify both the omitted points and the order of the selected points.
struct Strips {
    struct Four {
        double x[4], y[4], z[4];
        u32 id[4];
    };
    struct Band {
        double low, high, hmin, hmax, t0, scale, gap;
        u32 first, end, base, bins, block;
    };
    struct Window { u32 offset; float left, right; };
    vector<Four> blocks;
    vector<Band> bands;
    vector<Window> windows;
    vector<u32> route;
    int a, b, m;
    double sign;
    size_t bytes() const {
        return allocated(blocks)+allocated(bands)+allocated(windows)+allocated(route);
    }
    static double coord(const Point& p, int i) {
        return i == 0 ? p.x : i == 1 ? p.y : p.z;
    }
    static u32 bucket(double x) { return u32(std::clamp((x+1)*2048.,0.,4096.)); }
    bool make(const Point* p, u32 n) {
        if (n<128) return false;
        for (m=0;m<3;m++) {
            sign=coord(*p,m)<0 ? -1 : 1;
            u32 i=0;
            while(i<n && coord(p[i],m)*sign>.6) ++i;
            if (i<n) continue;
            for(int k=1;k<=2;k++) {
                b=(m+k)%3;
                a=3-m-b;
                if (partition(p,n)) return true;
                bands.clear();
            }
        }
        return false;
    }
    bool partition(const Point* p, u32 n) {
        struct Key { double t,y,h; u32 row; };
        vector<Key> keys;
        keys.reserve(n);
        for(u32 i=0;i<n;i++) {
            double x=coord(p[i],a), z=coord(p[i],m), h=std::sqrt(x*x+z*z);
            keys.push_back({x/h,coord(p[i],b),h,i});
        }
        std::sort(keys.begin(),keys.end(),[](auto l,auto r){return l.y<r.y;});
        for(u32 i=0,j;i<n;i=j) {
            for(j=i+1;j<n && keys[j].y-keys[j-1].y<.002;j++) {}
            double low=keys[i].y, high=keys[j-1].y;
            if(j-i<64 || high-low>.0003) return false;
            double hmin=2,hmax=0;
            for(u32 u=i;u<j;u++) {
                hmin=std::min(hmin,keys[u].h);
                hmax=std::max(hmax,keys[u].h);
            }
            double gap=std::min(i ? low-keys[i-1].y : 3.,j<n ? keys[j].y-high : 3.);
            bands.push_back({low,high,hmin,hmax,0,0,gap,i,j,0,0,0});
        }
        for(auto& s:bands) {
            std::sort(keys.begin()+s.first,keys.begin()+s.end,[](auto l,auto r){return l.t<r.t;});
            s.t0=keys[s.first].t;
            double width=keys[s.end-1].t-s.t0;
            if(width<.001) return false;
            s.bins=(s.end-s.first+3)/4;
            s.scale=s.bins/width;
        }
        route.resize(4097);
        for(u32 i=0,j=0;i<route.size();i++) {
            double y=(i+.5)/2048.-1;
            while(j+1<bands.size() && 2*y>bands[j].high+bands[j+1].low) ++j;
            route[i]=j;
        }
        blocks.reserve(n/4+bands.size());
        windows.reserve(n/4+bands.size());
        for(auto& s:bands) {
            s.base=windows.size();
            u32 base=s.block=blocks.size();
            for(u32 i=s.first;i<s.end;i+=4) {
                auto& f=blocks.emplace_back();
                for(u32 j=0;j<4 && i+j<s.end;j++) {
                    const auto& v=p[keys[i+j].row];
                    f.x[j]=v.x; f.y[j]=v.y; f.z[j]=v.z; f.id[j]=v.id;
                }
            }
            u32 i=s.first;
            for(u32 k=0;k<s.bins;k++) {
                double center=s.t0+(k+.5)/s.scale;
                while(i<s.end && keys[i].t<center) ++i;
                u32 start=std::min((s.end-s.first-32)/4,std::max(4u,(i-s.first+2)/4)-4);
                u32 j=s.first+start*4;
                windows.push_back({base+start,j==s.first ? -4.f : up(keys[j-1].t),
                                   j+32==s.end ? 4.f : down(keys[j+32].t)});
            }
        }
        return true;
    }

    struct Extension {
        const Strips& owner;
        const Band& band;
        double t,weight,other2;
        // Continue in blocks from both window edges if density made the
        // initial longitude bound insufficient. Each block is disjoint.
        __attribute__((noinline)) bool finish(const Four* f,const Point& q,
                                               double lower,rows::Top& top) const {
            if(top.worst()+1.e-14>=other2) return false;
            const Four* base=owner.blocks.data()+band.block;
            int start=int(f-base)*4, size=int(band.end-band.first);
            for(int step:{-1,1}) {
                int pos=step<0 ? start-1 : start+64;
                while(pos>=0 && pos<size) {
                    const Four& r=base[pos/4];
                    int i=pos%4;
                    Point p{r.x[i],r.y[i],r.z[i],0};
                    double x=coord(p,owner.a),z=coord(p,owner.m);
                    double dt=step*(x/std::sqrt(x*x+z*z)-t);
                    if(dt>0 && lower+weight*dt*dt>top.worst()+1.e-14) break;
                    for(int j=0;j<16 && pos>=0 && pos<size;j++,pos+=step) {
                        const Four& b=base[pos/4];
                        int k=pos%4;
                        double d=dist2(q,{b.x[k],b.y[k],b.z[k],0});
                        if(d<=top.worst()) top.add({d,b.id[k]});
                    }
                }
            }
            return true;
        }
    };

    // The window's doubles are exact API distances. The cheaper ordering keys
    // are monotone, so a strict boundary between buckets suffices.
    template<int R> static inline bool select(const Four* f,const Query& query,double lower,double outside,
                              u32* out,size_t& count,const Extension* extra=nullptr) {
        const Point& q=query.center;
        constexpr u32 mask=R==8?31:63;
        double d[4*R];
        rows::V k[R], best[3];
        const rows::V lane={0,1,2,3};
#pragma clang loop unroll(full)
        for(int i=0;i<R;i++) {
            auto pair=[&](int j){
                auto x=vld1q_f64(f[i].x+j)-q.x;
                auto y=vld1q_f64(f[i].y+j)-q.y;
                auto z=vld1q_f64(f[i].z+j)-q.z;
                auto v=(x*x+y*y)+z*z;
                vst1q_f64(d+4*i+j,v);
                return vcvt_f32_f64(vmaxq_f64(v-lower,vdupq_n_f64(0)));
            };
            auto x=pair(0),y=pair(2);
            k[i]=(vreinterpretq_u32_f32(vcombine_f32(x,y))&~mask) | (lane+u32(i*4));
        }
        rows::smallest<R>(k,best);
        u32 slots[12];
        for(int i=0;i<3;i++) vst1q_u32(slots+i*4,best[i]&mask);
        if((best[2][1]&~mask)==(best[2][2]&~mask)) return false;
        rows::V ties=vdupq_n_u32(0);
        for(int i=0;i<3;i++) {
            auto next=vextq_u32(best[i],best[(i+1)%3],1);
            auto same=vceqq_u32(best[i]&~mask,next&~mask);
            if(i==2) same&=rows::V{~0u,0,0,0};
            ties|=same;
        }
        if(vmaxvq_u32(ties)) return false;
        if(d[slots[9]]>=outside) {
            if constexpr(R==8) return false;
            rows::Top top;
            top.n=10;
            for(int i=0;i<10;i++) {
                u32 j=slots[i];
                top.h[i]={d[j],f[j/4].id[j%4]};
            }
            if(!extra->finish(f,q,lower,top)) return false;
            count=0;
            while(count<10 && top.h[count].d<=query.radius2) {
                out[count]=top.h[count].id;
                count++;
            }
            return true;
        }
#pragma clang loop unroll(full)
        for(int i=0;i<10;i++) out[i]=f[slots[i]/4].id[slots[i]%4];
        count=10;
        while(count && d[slots[count-1]]>query.radius2) --count;
        return true;
    }
    bool search(const Query& q,u32* out,size_t& count) const {
        double x=coord(q.center,a), y=coord(q.center,b), z=coord(q.center,m);
        const auto& s=bands[route[bucket(y)]];
        if(sign*z<=.5) return false;
        double h=std::sqrt(x*x+z*z), t=x/h;
        double pos=(t-s.t0)*s.scale;
        if(!(pos>=0 && pos<s.bins)) return false;
        auto w=windows[s.base+u32(pos)];
        const auto* f=blocks.data()+w.offset;

        double db=std::max({s.low-y,y-s.high,0.});
        double dh=std::max({s.hmin-h,h-s.hmax,0.});
        double other=s.gap-db;
        if(other<=0) return false;
#ifndef ASTRA_NARROW
        // In dense bands a small amount of latitude noise can hide many
        // contenders. Buy a larger certificate before touching the tree.
        if(db>0 && db*(s.high-s.low)*s.scale*s.scale>1.25) {
            u32 offset=std::clamp(w.offset-std::min(w.offset,4u),s.block,
                                   s.block+(s.end-s.first)/4-16);
            f=blocks.data()+offset;
            for(int i=0;i<16;i++) __builtin_prefetch(f+i);
            auto project=[&](const Four& row,int lane){
                Point p{row.x[lane],row.y[lane],row.z[lane],0};
                double u=coord(p,a),v=coord(p,m);
                return u/std::sqrt(u*u+v*v);
            };
            double left=offset==s.block ? -4 : project(*f,0);
            double right=4*(offset+16-s.block)==s.end-s.first ? 4 : project(f[15],3);
            double dt=std::max(0.,std::min(t-left,right-t));
            double lower=db*db+dh*dh;
            double outside=std::min(other*other,lower+h*s.hmin*dt*dt)-1.e-14;
            Extension extra{*this,s,t,h*s.hmin,other*other};
            return select<16>(f,q,lower,outside,out,count,&extra);
        }
#endif
        for(int i=0;i<8;i++) __builtin_prefetch(f+i);
        double dt=std::max(0.,std::min(t-w.left,w.right-t));
        double lower=db*db+dh*dh;
        double outside=std::min(other*other,lower+h*s.hmin*dt*dt)-1.e-14;
        return select<8>(f,q,lower,outside,out,count);
    }
};
