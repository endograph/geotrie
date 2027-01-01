// Paired warm latency: each block of 64 queries keeps its best time over 30
// passes. A pass covers 8192 distinct queries so branch predictors cannot learn
// the sequence. Engines alternate pass by pass, so contention hits all alike.
//  compare N SEED SHAPE
// qbvh is my reduction of the generation 1 hardware-neon kernel: 4-ary float
// boxes tested in one NEON pass, 32-point leaves, doubles for survivors.
#define main bench_main
#include "bench.cpp"
#undef main
#include <numeric>
struct Qbvh {
    struct alignas(128) Node { float lo[3][4], hi[3][4]; uint32_t kid[4], count[4]; };
    std::vector<Node> nodes; std::vector<Point> pts; std::vector<float> c[3];
    static double at(const Point& a, int k) { return Tree::at(a, k); }
    size_t cut(size_t a, size_t b) {
        double l[3]={9,9,9}, h[3]={-9,-9,-9}; for(size_t i=a;i<b;i++) for(int k=0;k<3;k++){ l[k]=std::min(l[k],at(pts[i],k)); h[k]=std::max(h[k],at(pts[i],k)); }
        int k=0; for(int j=1;j<3;j++) if(h[j]-l[j]>h[k]-l[k]) k=j;
        size_t m=(a+b)/2; std::nth_element(pts.begin()+a,pts.begin()+m,pts.begin()+b,[&](auto& x,auto& y){return at(x,k)<at(y,k);}); return m;
    }
    uint32_t make(size_t a, size_t b) {
        uint32_t me=nodes.size(); nodes.push_back({}); size_t m=cut(a,b), e[5]={a,cut(a,m),m,cut(m,b),b};
        for(int s=0;s<4;s++){
            for(int k=0;k<3;k++){ double l=9,h=-9; for(size_t i=e[s];i<e[s+1];i++){ l=std::min(l,at(pts[i],k)); h=std::max(h,at(pts[i],k)); } nodes[me].lo[k][s]=std::nextafter((float)l,-9.f); nodes[me].hi[k][s]=std::nextafter((float)h,9.f); }
            size_t n=e[s+1]-e[s]; uint32_t kid=n<=32?e[s]:make(e[s],e[s+1]); nodes[me].kid[s]=kid; nodes[me].count[s]=n<=32?n:0;
        }
        return me;
    }
    Qbvh(const std::vector<Point>& p):pts(p){ make(0,pts.size()); for(int k=0;k<3;k++){ for(auto& x:pts) c[k].push_back((float)at(x,k)); c[k].resize(pts.size()+4,9.f); } }
    void find(const Point& q, uint32_t* out) const {
        Top t; struct E{float d;uint32_t kid,count;} st[128]; int n=0; st[n++]={0,0,0}; float lim=9;
        float32x4_t Q[3]={vdupq_n_f32((float)q.x),vdupq_n_f32((float)q.y),vdupq_n_f32((float)q.z)};
        while(n){ E e=st[--n]; if(e.d>lim) continue;
            if(e.count){ for(uint32_t i=0;i<e.count;i+=4){ float32x4_t d=vdupq_n_f32(0); for(int k=0;k<3;k++){ float32x4_t x=vsubq_f32(vld1q_f32(&c[k][e.kid+i]),Q[k]); d=vfmaq_f32(d,x,x);}
                    uint32x4_t ok=vcleq_f32(d,vdupq_n_f32(lim)); if(!vmaxvq_u32(ok)) continue;
                    for(uint32_t j=i;j<std::min(i+4,e.count);j++) if(ok[j-i]) t.add(dist2(q,pts[e.kid+j]),pts[e.kid+j].id);
                    if(t.n==10){ float r=std::sqrt((float)t.h[9].d)+2e-6f; lim=r*r; } }
                continue; }
            const Node& o=nodes[e.kid]; float32x4_t d=vdupq_n_f32(0); for(int k=0;k<3;k++){ float32x4_t x=vmaxq_f32(vdupq_n_f32(0),vmaxq_f32(vsubq_f32(vld1q_f32(o.lo[k]),Q[k]),vsubq_f32(Q[k],vld1q_f32(o.hi[k])))); d=vfmaq_f32(d,x,x);}
            int base=n; for(int s=0;s<4;s++) if(d[s]<=lim){ E x{d[s],o.kid[s],o.count[s]}; int j=n++; while(j>base&&st[j-1].d<x.d){st[j]=st[j-1];--j;} st[j]=x; }
        }
        for(int i=0;i<10;i++) out[i]=t.h[i].id;
    }
};
int main(int, char** v) {
    size_t n = atol(v[1]); std::mt19937_64 rng(atol(v[2])); int mode = atoi(v[3]);
    std::vector<Point> p, q; constexpr int Q = 8192, B = 64, R = 30;
    for (size_t i = 0; i < n; i++) p.push_back(sample(rng, mode, uint32_t(i*2654435761u)));
    for (int i = 0; i < Q; i++) q.push_back(sample(rng, mode, 0));
    void* a = build(p.data(), n); Qbvh g(p); void* c[4]; int leaf[4] = {8,16,32,64}; for (int i=0;i<4;i++) c[i] = control(p.data(), n, leaf[i]);
    auto run = [&](int e, const Point& x, uint32_t* o) { if (e == 0) nearest(a, x, o); else if (e == 1) g.find(x, o); else lookup(c[e-2], x, o); };
    size_t bad = 0; for (auto& x : q) { Answer o, r; run(0,x,o.data()); run(3,x,r.data()); bad += o != r; run(1,x,o.data()); bad += o != r; }
    double sum[6] = {};
    std::vector<std::array<double,6>> best(Q/B); for (auto& x : best) x.fill(1e18);
    for (int r = 0; r < R; r++) for (int e = 0; e < 6; e++) for (int b = 0; b < Q; b += B) {
        uint32_t o[10] = {}; size_t j = 0; auto t = Clock::now();
        for (int i = 0; i < B; i++) { run(e, q[b+i+j], o); j = (o[0]^o[9]) == 0xffffffffu && o[4] == 77; __asm__("" : "+r"(j)); }
        best[b/B][e] = std::min(best[b/B][e], std::chrono::duration<double,std::nano>(Clock::now()-t).count()/B);
    }
    for (auto& x : best) for (int e = 0; e < 6; e++) sum[e] += x[e]*B/Q;
    double nano = *std::min_element(sum+2, sum+6);
    printf("%s n %zu: atlas %.1f ns  qbvh %.1f  nano8/16/32/64 %.0f %.0f %.0f %.0f | vs best nano %.1fx, vs qbvh %.1fx, mismatches %zu\n", (const char*[]){"sphere","urban","roads"}[mode], n, sum[0], sum[1], sum[2], sum[3], sum[4], sum[5], nano/sum[0], sum[1]/sum[0], bad);
}
