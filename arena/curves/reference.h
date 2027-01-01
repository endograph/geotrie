#pragma once
#include "api.h"
#include <algorithm>
namespace lab {
using namespace curve;
using U=uint64_t;
inline U spread(U x) {
    x=(x|x<<16)&0x0000ffff0000ffffULL;
    x=(x|x<<8)&0x00ff00ff00ff00ffULL;
    x=(x|x<<4)&0x0f0f0f0f0f0f0f0fULL;
    x=(x|x<<2)&0x3333333333333333ULL;
    return (x|x<<1)&0x5555555555555555ULL;
}
inline void turn(XY& p,unsigned x,unsigned y) {
    if(!y) {
        if(x) { p.x=~p.x; p.y=~p.y; }
        std::swap(p.x,p.y);
    }
}
template<bool hilbert> struct Fixed {
    [[clang::noinline]] U key(XY p) const {
        if constexpr(!hilbert) return spread(p.x)*2+spread(p.y);
        U k=0;
        for(int i=31;i>=0;--i) {
            unsigned a=(p.x>>i)&1,b=(p.y>>i)&1;
            k=(k<<2)|((3*a)^b);
            turn(p,a,b);
        }
        return k;
    }
    XY point(U k) const {
        XY p{};
        for(unsigned i=0;i<32;++i,k>>=2) {
            unsigned a=(k>>1)&1,b=k&1;
            if constexpr(hilbert) { b^=a; turn(p,a,b); }
            unsigned bit=1u<<i;
            p.x=(p.x&(bit-1))|(a<<i);
            p.y=(p.y&(bit-1))|(b<<i);
        }
        return p;
    }
    Box box(U k,unsigned d) const {
        if(!d) return {{0,0},{UINT32_MAX,UINT32_MAX}};
        unsigned s=(64-d)/2;
        uint32_t mask=(1u<<s)-1;
        auto a=point(k),b=a;
        if(d&1) b=point(k^(U(1)<<(63-d)));
        return {{std::min(a.x,b.x)&~mask,std::min(a.y,b.y)&~mask},
                {std::max(a.x,b.x)|mask,std::max(a.y,b.y)|mask}};
    }
};
}
