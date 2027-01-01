#include "background.h"
#include "../mutable/memory.h"
#include <filesystem>
using namespace paged;
using Clock=chrono::steady_clock;
double us(Clock::time_point t){return chrono::duration<double,micro>(Clock::now()-t).count();}
struct Probe {uint64_t hash=0; double median=0;};
template<class Engine> Probe probe(Engine& m,bool hot){
    mt19937 rng(81073);
    vector<double> times;
    Probe p;
    Stats s;
    for(int i=0;i<1000;i++){
        auto axis=[&](){return hot?Side/4+int(rng()%8192):int(rng()%Side);};
        Top t({axis(),axis(),0},array{1000,5000,20000}[rng()%3]);
        auto begin=Clock::now();
        m.search(t,s);
        times.push_back(us(begin));
        p.hash=p.hash*31+t.n;
        for(int j=0;j<t.n;j++)p.hash=p.hash*71+t.hits[j].first*19+t.hits[j].second;
    }
    sort(times.begin(),times.end());
    p.median=times[499];
    return p;
}
template<class Engine> pair<Probe,Probe> trial(Engine& m,int points,bool waves,const string& dir){
    mt19937 rng(42);
    int batches=waves?2000:4000;
    vector<double> times;
    times.reserve(batches);
    Background::Status status{};
    auto start=Clock::now();
    for(int b=0;b<batches;b++){
        array<Point,64> batch;
        for(int j=0;j<64;j++){
            int id=(j%2==0)?int(rng()%points):int(rng()%8192);
            auto axis=[&](){return j%2?Side/4+int(rng()%8192):int(rng()%Side);};
            if(waves){
                int base=Side/4+(b/250)*16384;
                batch[j]={base+int(rng()%8192),base+int(rng()%8192),b*64+j};
            }else batch[j]={axis(),axis(),id};
        }
        auto t=Clock::now();
        m.apply(batch);
        times.push_back(us(t));
    }
    auto foreground=us(start);
    if constexpr(is_same_v<Engine,Background>){
        status=m.status();
        m.drain();
    }
    auto drained=us(start);
    m.checkpoint();
    auto total=us(start);
    auto counts=m.counts();
    auto hot=probe(m,true),uniform=probe(m,false);
    sort(times.begin(),times.end());
    printf("%.0f,%.0f,%.2f,%.2f,%.2f,%.2f,%ld,%zu,%zu,%ld,%ld,%ld,%lld,%.3f,%.3f,%llu,%llu,%ld\n",
        64e6*batches/foreground,64e6*batches/total,times[batches/2-1],times[99*batches/100-1],
        (drained-foreground)/1000,(total-drained)/1000,status.merges,status.eligible,status.queued,
        counts[0],counts[1],counts[2],(long long)filesystem::file_size(dir+"/changes.db"),
        hot.median,uniform.median,(unsigned long long)hot.hash,(unsigned long long)uniform.hash,peak());
    return {hot,uniform};
}
int main(int argc,char** argv){
    if(argc!=5)return 2;
    string dir=argv[1],mode=argv[2];
    bool waves=string(argv[3])=="waves";
    int trigger=waves?512:1024;
    pair<Probe,Probe> result;
    require(!filesystem::exists(dir+"/changes.db"));
    printf("%s,%s,%s,",argv[3],argv[4],argv[2]);
    if(mode=="worker" || mode=="idle" || mode=="light"){
        Background engine(dir,trigger,32,mode=="idle"?0:mode=="light"?1:3,5000);
        result=trial(engine,engine.points(),waves,dir);
    }else{
        Mixed engine(dir,32768,64,64,mode=="inline"?trigger:0,32);
        result=trial(engine,engine.baseCount,waves,dir);
    }
    Mixed reopened(dir);
    require(probe(reopened,true).hash==result.first.hash);
    require(probe(reopened,false).hash==result.second.hash);
}
