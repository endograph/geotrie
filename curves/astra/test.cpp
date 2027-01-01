#include "api.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <random>
#include <vector>
using namespace curve;
using U=uint64_t;
bool same(XY a, XY b) { return a.x==b.x && a.y==b.y; }
bool inside(Box b,XY p) {
    return p.x>=b.lo.x && p.y>=b.lo.y && p.x<=b.hi.x && p.y<=b.hi.y;
}

void verify(std::vector<XY> data, std::vector<Window> windows) {
    std::mt19937_64 rng(954);
    Model* a=compile(data.data(),data.size(),windows.data(),windows.size());
    assert(bytes(a)<=1048576);
    std::shuffle(data.begin(),data.end(),rng);
    Model* b=compile(data.data(),data.size(),windows.data(),windows.size());
    assert(bytes(a)==bytes(b));
    for(XY p:data) assert(same(decode(a,encode(a,p)),p));
    for(unsigned i=0;i<1000;++i) {
        U k=i<2 ? (i?UINT64_MAX:0) : rng();
        XY p=decode(a,k);
        assert(encode(a,p)==k && encode(b,p)==k);
        if(i<data.size()) { p=data[i]; k=encode(a,p); }
        for(unsigned depth=0;depth<=64;++depth) {
            U mask=depth==64?0:UINT64_MAX>>depth;
            Box box=bounds(a,k,depth), alt=bounds(b,k^mask,depth);
            assert(same(box.lo,alt.lo) && same(box.hi,alt.hi) && inside(box,p));
            U x=U(box.hi.x)-box.lo.x+1, y=U(box.hi.y)-box.lo.y+1;
            assert(std::min(x,y)==(1ULL<<((64-depth)/2)));
            assert(std::max(x,y)==(1ULL<<((65-depth)/2)));
            for(auto u:{box.lo.x,box.hi.x}) for(auto v:{box.lo.y,box.hi.y})
                assert(((encode(a,{u,v})^k)&~mask)==0);
            if(depth<64) {
                Box other=bounds(a,k^(1ULL<<(63-depth)),depth+1);
                assert(inside(box,other.lo)&&inside(box,other.hi)&&!inside(other,p));
            }
        }
    }
    // Enumerate complete 256-key intervals, including empty regions.
    for(unsigned i=0;i<32;++i) {
        U start=(i<data.size()?encode(a,data[i]):rng())&~255ULL;
        Box box=bounds(a,start,56);
        bool seen[256]{};
        for(unsigned j=0;j<256;++j) {
            XY p=decode(a,start+j);
            assert(inside(box,p));
            unsigned rank=16*(p.x-box.lo.x)+p.y-box.lo.y;
            assert(!seen[rank]); seen[rank]=true;
        }
    }
    release(a); release(b);
}
int main() {
    verify({},{});
    verify({{0,0},{UINT32_MAX,UINT32_MAX}},{});
    verify(std::vector<XY>(257,{UINT32_MAX,0}),{{{0,0},0}});
    std::vector<XY> points;
    for(unsigned x:{0u,1u,0x7fffffffu,0x80000000u,UINT32_MAX})
        for(unsigned y:{0u,1u,0x7fffffffu,0x80000000u,UINT32_MAX})
            for(unsigned i=0;i<20;++i) points.push_back({x,y});
    verify(points,{{{0,UINT32_MAX},UINT32_MAX}});
    std::mt19937_64 rng(54);
    for(int i=0;i<4097;++i) points.push_back({uint32_t(rng()),uint32_t(rng())});
    verify(points,{{{1,2},1000000},{{3,4},120000000}});
    puts("astra passed");
}
