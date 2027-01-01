// Fast developer bench for one shape. Same sampling as arena/gen2/driver.cpp.
//   bench N SEED SHAPE [check]
// lat = each query depends on the previous answer. thr = plain loop.
#include "entry.cpp"
#include <array>
#include <chrono>
#include <iostream>
#include <random>
void* control(const Point*,size_t,int); void release(void*); void lookup(void*,const Point&,uint32_t*);
using Clock=std::chrono::steady_clock; using Answer=std::array<uint32_t,10>;
Point sample(std::mt19937_64& rng,int mode,uint32_t id){
    auto u=[&](){return std::generate_canonical<double,53>(rng);};
    std::normal_distribution<double> gauss;
    double a=asin(2*u()-1), b=6.283185307179586*u();
    if(mode==1 && u()<.9){ int city=int(u()*24); a=.9*sin(4.7*city)+.001*gauss(rng); b=3.141592653589793+city*2.4+.001*gauss(rng); }
    else if(mode==2){ a=(int(u()*20)-10)*.03+.000003*gauss(rng); b=3.1+.4*u(); }
    return {cos(a)*cos(b),cos(a)*sin(b),sin(a),id};
}
int main(int c,char** v){
    size_t n=atol(v[1]); std::mt19937_64 rng(atol(v[2])); int mode=atoi(v[3]); bool check=c>4;
    std::vector<Point> p,q; for(size_t i=0;i<n;i++) p.push_back(sample(rng,mode,uint32_t(i*2654435761u)));
    size_t Q=check?200000:12000; for(size_t i=0;i<Q;i++) q.push_back(sample(rng,mode,0));
    auto ns=[](auto d){return std::chrono::duration<double,std::nano>(d).count();};
    auto t=Clock::now(); void* s=build(p.data(),n); double ms=ns(Clock::now()-t)/1e6;
    std::vector<Answer> a(Q); std::vector<double> time;
    for(size_t i=0;i<Q;i++){ auto b=Clock::now(); nearest(s,q[i],a[i].data()); auto e=ns(Clock::now()-b); if(i>=2000) time.push_back(e); }
    double first=0; for(double x:time) first+=x; first/=time.size();
    auto pct=[&](std::vector<double>& v,double f){ std::sort(v.begin(),v.end()); return v[size_t(v.size()*f)]; };
    double p50=pct(time,.5),p99=pct(time,.99),b50=p50,b99=p99;
    for(int r=0;r<(check?0:20);r++){ time.clear(); Answer o; for(size_t i=2000;i<Q;i++){ auto b=Clock::now(); nearest(s,q[i],o.data()); time.push_back(ns(Clock::now()-b)); } b50=std::min(b50,pct(time,.5)); b99=std::min(b99,pct(time,.99)); }
    double tick=0; for(double x:time) tick+=x; tick/=time.size();
    double lat=1e9,thr=1e9; Answer o{};
    for(int r=0;r<(check?1:5);r++){
        t=Clock::now(); for(size_t i=2000;i<Q;i++){ size_t j=i+(o[0]==1234567u&&o[9]==7654321u); nearest(s,q[j<Q?j:i],o.data()); __asm__ volatile("isb"); } lat=std::min(lat,ns(Clock::now()-t)/(Q-2000));
        t=Clock::now(); for(size_t i=2000;i<Q;i++) nearest(s,q[i],a[i].data()); thr=std::min(thr,ns(Clock::now()-t)/(Q-2000));
    }
    size_t bad=0;
    if(check){ void* r=control(p.data(),n,16); for(size_t i=0;i<Q;i++){ Answer x; lookup(r,q[i],x.data()); if(x!=a[i]) for(int j=0;j<10;j++) if(x[j]!=a[i][j]){bad++;break;} } release(r); }
    printf("mode %d n %zu build %.0f ms first mean %.1f p50 %.0f p99 %.0f | best p50 %.0f p99 %.0f timed mean %.1f | lat %.1f thr %.1f bad %zu\n",mode,n,ms,first,p50,p99,b50,b99,tick,lat,thr,bad);
#ifdef STATS
    printf("refined %zu ambiguous %zu\n",refined,ambiguous);
#endif
    destroy(s);
}
