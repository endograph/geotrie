#include "tree.h"
#include <chrono>
#include <cstdio>
#include <random>
using namespace moving;
constexpr int N=2000000;
template<bool Compact>
void run(int round,bool jump,const std::vector<Point>& initial,const std::vector<Point>& changes){
    BasicTree<Compact> tree(N);
    for(auto p:initial)tree.put(p);
    auto start=std::chrono::steady_clock::now();
    for(auto p:changes)tree.put(p);
    double ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count();
    for(int i=0;i<100;i++){
        Point p=changes[i];
        Top t(p,0);
        tree.search(t);
        if(!t.n)std::abort();
    }
    std::printf("%d,%s,%s,%.2f,%zu\n",round,jump?"jump":"local",Compact?"compact":"original",ns/changes.size(),tree.bytes());
}
int main(){
    std::puts("round,traffic,variant,ns_per_move,tree_B");
    std::mt19937 rng(42);
    std::vector<Point> initial;
    for(int i=0;i<N;i++)initial.push_back({int(rng()%Side),int(rng()%Side),i});
    for(bool jump:{false,true}){
        auto changes=initial;
        std::shuffle(changes.begin(),changes.end(),rng);
        changes.resize(500000);
        for(auto& p:changes){
            auto next=[&](int x){return jump?int(rng()%Side):std::clamp(x+int(rng()%601)-300,0,Side-1);};
            p.x=next(p.x);p.y=next(p.y);
        }
        for(int i=1;i<=4;i++){
            if(i%2) run<false>(i,jump,initial,changes);
            run<true>(i,jump,initial,changes);
            if(!(i%2)) run<false>(i,jump,initial,changes);
        }
    }
}
