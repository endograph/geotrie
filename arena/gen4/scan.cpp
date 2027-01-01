// Independent exhaustive engine for small-fixture harness checks.
#include "api.h"
#include <algorithm>
#include <array>
#include <utility>
namespace g4 {
struct Scan { const Point* p; const Tags* t; size_t n; };
void* create(const Point* p,const Tags* t,size_t n){return new Scan{p,t,n};}
void release(void* s){delete static_cast<Scan*>(s);}
size_t bytes(void*){return sizeof(Scan);}
size_t search(void* state,const Query& q,uint32_t out[10]) {
    const auto& s=*static_cast<Scan*>(state);
    std::array<std::pair<double,uint32_t>,11> best;
    size_t n=0;
    for(size_t i=0;i<s.n;++i) {
        auto w=s.t[i].words;
        if(!q.term.empty() && w[0]!=q.term && w[1]!=q.term && w[2]!=q.term) continue;
        double d=dist2(q.center,s.p[i]);
        if(d>q.radius2) continue;
        best[n]={d,s.p[i].id};
        for(size_t j=n;j && best[j]<best[j-1];--j) std::swap(best[j],best[j-1]);
        if(n<10) ++n;
    }
    for(size_t i=0;i<n;++i) out[i]=best[i].second;
    return n;
}
}
