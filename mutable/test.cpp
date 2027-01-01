#include "tree.h"
#include <cassert>
#include <random>
#include <cstdio>
using namespace moving;
template<bool Pool> void checkCapacityRecovery() {
    // Cycle two leaves through 32/32 and 16/48 without changing topology.
    BasicTree<true,16,0,Pool> tree(65);
    for(int i=0;i<65;i++)
        tree.put({i<32?0:Side-1,i==64?Side-1:0,i});
    size_t baseline=tree.bytes();
    for(int cycle=0;cycle<100;cycle++) {
        for(int i=0;i<16;i++) tree.put({Side-1,0,i});
        for(int i=0;i<16;i++) tree.put({0,0,i});
        if(Pool && cycle==0) baseline=tree.bytes();
        assert(tree.bytes()==baseline);
        Top t({0,0,0},0);
        tree.search(t);
        assert(t.n==10 && t.hits[9].second==9);
    }
}
int main() {
    checkCapacityRecovery<false>();
    checkCapacityRecovery<true>();
    constexpr int N=2048;
    Tree tree(N);
    std::vector<Point> live(N);
    std::mt19937 rng(31415);
    int checks=0;
    auto check=[&](Point p,int r) {
        Top a(p,r);
        tree.search(a);
        std::vector<Top::Hit> hits;
        for(auto v:live) if(v.x>=0) {
            auto d=square(v.x-p.x)+square(v.y-p.y);
            if(d<=square(r))hits.emplace_back(d,v.id);
        }
        std::sort(hits.begin(),hits.end());
        assert(a.n==std::min<int>(10,hits.size()));
        assert(std::equal(a.hits.begin(),a.hits.begin()+a.n,hits.begin()));
        ++checks;
    };
    for(int i=N-1;i>=0;--i) tree.put(live[i]={0,0,i});
    check({0,0,0},0);
    // Release overflow blocks out of row order and recycle them in a second cell.
    for(int i=0;i<N;i+=2) {
        tree.put(live[i]={Side-1,Side-1,i});
        if(i%128==0) {check({0,0,0},0);check({Side-1,Side-1,0},0);}
    }
    for(int i=0;i<N;++i) {tree.remove(i);live[i].x=-1;}
    check({0,0,0},Side);
    for(int i=0;i<50000;++i) {
        int id=rng()%N;
        if(rng()%5==0) {tree.remove(id);live[id].x=-1;}
        else {
            int x=rng()%Side,y=rng()%Side;
            if(i%2) {x=Side/2+int(rng()%11)-5;y=Side/2;}
            if(i%23==0) x=y=Side-1;
            tree.put(live[id]={x,y,id});
        }
        if(i%20==0) {
            check({Side/2,Side/2,0},rng()%6);
            check({int(rng()%Side),int(rng()%Side),0},rng()%(2*Side));
            check({Side-1,Side-1,0},0);
        }
    }
    // Cross every power-of-two boundary with a fully populated tree.
    for(int half=1;half<Side;half*=2) {
        for(int i=0;i<128;++i)
            tree.put(live[i]={half-1,half-1,i});
        for(int i=0;i<128;++i) {
            tree.put(live[i]={half,half,i});
            if(i==0 || i==63 || i==64 || i==127) {
                check({half-1,half-1,0},0);
                check({half,half,0},0);
            }
        }
    }
    printf("%d comparisons passed\n",checks);
}
