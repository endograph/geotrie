#include "tree.h"
#include "memory.h"
#include <chrono>
#include <random>
using namespace moving;
using Clock=std::chrono::steady_clock;
constexpr int N=2000000;
int main(int argc,char** argv){
    if(argc!=4)return 2;
    int rounds=std::stoi(argv[2]);
    std::mt19937 rng(std::stoi(argv[3]));
    Tree tree(N);
    auto draw=[&](int id){return Point{int(rng()%Side),int(rng()%Side),id};};
    for(int i=0;i<N;++i)tree.put(draw(i));
    long long moves=0;
    for(int i=0;i<=rounds;i++){
        int count=i==0?0:i==1?64000:i==2?436000:500000;
        auto begin=Clock::now();
        for(int j=0;j<count;j++){
            int id=rng()%N;
            tree.put(draw(id));
        }
        double ns=std::chrono::duration<double,std::nano>(Clock::now()-begin).count();
        moves+=count;
        size_t total=tree.bytes(),rows=tree.rowBytes(),directory=tree.directoryBytes();
        long resident=rss(),high=peak();
        std::mt19937 q(99);
        uint64_t hash=0;
        for(int j=0;j<256;j++){
            Top t({int(q()%Side),int(q()%Side),-1},20000);
            tree.search(t);
            for(int k=0;k<t.n;k++)hash=hash*31+t.hits[k].first*17+t.hits[k].second;
        }
        std::printf("%s,%s,%lld,%zu,%zu,%zu,%ld,%ld,%.2f,%llu\n",argv[1],argv[3],moves,total,rows,directory,resident,high,count?ns/count:0,(unsigned long long)hash);
        std::fflush(stdout);
    }
}
