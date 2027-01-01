#include "native.h"
#include "mixed.h"
#include "../mutable/memory.h"
#include <chrono>
using namespace paged;
using Clock=chrono::steady_clock;
double elapsed(Clock::time_point start){return chrono::duration<double,micro>(Clock::now()-start).count();}
#include "probe.h"
template<class DB> void trial(string dir,bool waves){
    mt19937 rng(42);
    int batches=waves?2000:4000;
    unique_ptr<DB> db;
    if constexpr(is_same_v<DB,Native>)db=make_unique<DB>(dir,8,Layout::Full);
    else db=make_unique<DB>(dir);
    vector<double> times;
    times.reserve(batches);
    auto begin=Clock::now();
    for(int b=0;b<batches;b++){
        array<Point,64> batch;
        for(int j=0;j<64;j++){
            int id=(j%2==0)?int(rng()%db->baseCount):int(rng()%8192);
            auto axis=[&](){return j%2?Side/4+int(rng()%8192):int(rng()%Side);};
            if(waves){
                int base=Side/4+(b/250)*16384;
                batch[j]={base+int(rng()%8192),base+int(rng()%8192),b*64+j};
            }else batch[j]={axis(),axis(),id};
        }
        auto start=Clock::now();db->apply(batch);times.push_back(elapsed(start));
    }
    double write=elapsed(begin);
    db->checkpoint();
    double total=elapsed(begin);
    auto a=probe(*db,true),b=probe(*db,false);
    long high=peak();
    db.reset();
    auto bytes=fs::file_size(dir+(is_same_v<DB,Native>?"/native/segment":"/changes.db"));
    db=make_unique<DB>(dir);
    require(probe(*db,true).hash==a.hash && probe(*db,false).hash==b.hash);
    sort(times.begin(),times.end());
    printf("%.0f,%.0f,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f,%.3f,%lld,%ld,%llu,%llu\n",
        batches*64e6/write,batches*64e6/total,(total-write)/1000,times[batches/2-1],times[batches*99/100-1],
        a.median,a.p99,b.median,b.p99,(long long)bytes,high,(unsigned long long)a.hash,(unsigned long long)b.hash);
}
int main(int argc,char** argv){
    if(argc!=5)return 2;
    string dir=argv[1];
    require(!fs::exists(dir+"/native") && !fs::exists(dir+"/changes.db"));
    printf("%s,%s,%s,",argv[2],argv[3],argv[4]);
    if(string(argv[2])=="native")trial<Native>(dir,string(argv[3])=="waves");
    else trial<Mixed>(dir,string(argv[3])=="waves");
}
