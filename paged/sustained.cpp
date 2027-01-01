#include "native.h"
#include "../mutable/memory.h"
#include <chrono>
#include <numeric>
using namespace paged;
using Clock=chrono::steady_clock;
double elapsed(Clock::time_point start){return chrono::duration<double,micro>(Clock::now()-start).count();}
#include "probe.h"
int main(int argc,char** argv){
    if(argc!=4)return 2;
    string dir=argv[1],mode=argv[2];
    require(!fs::exists(dir+"/native"));
    auto routing=mode=="routed"?Routing::Cells:Routing::Off;
    bool split=mode=="split" || mode=="routed";
    require(split || mode=="bounded" || mode=="tiered" || mode=="full");
    auto db=make_unique<Native>(dir,8,(split || mode=="bounded")?Layout::Bounded:
                                mode=="full"?Layout::Full:Layout::Tiered,routing);
    require(gcd(db->baseCount,104729)==1);
    mt19937 rng(42);
    bool continuous=getenv("CONTINUOUS")!=nullptr;
    double total=0;
    vector<double> times;
    constexpr int chunk=65536;
    for(int g=1;g<=48;g++){
        auto begin=Clock::now();
        for(int k=0;k<chunk;k+=64){
            array<Point,64> batch;
            for(int j=0;j<64;j++){
                int index=(g-1)*chunk+k+j;
                int id=(int64_t(index%(32*chunk))*104729)%db->baseCount;
                int x=rng()%Side,y=rng()%Side;
                if(g>32 && index%13==0)x=-1;
                batch[j]={x,y,id};
            }
            auto t=Clock::now();db->apply(batch);
            times.push_back(elapsed(t));
        }
        if(continuous?g<48:(g%8 && g!=31 && g!=47)){total+=elapsed(begin);continue;}
        auto start=Clock::now();
        // Both bounded policies pay for a single final file before final probes.
        bool consolidate=mode=="bounded" || (split && g==48);
        db->checkpoint(consolidate?Checkpoint::Consolidate:Checkpoint::Flush);
        double drain=elapsed(start);total+=elapsed(begin);
        auto m=db->metrics();
        if(mode=="bounded")fprintf(stderr,"interrupts=%llu\n",(unsigned long long)m.interrupts);
        auto hot=probe(*db,true),wide=probe(*db,false);
        if(getenv("ROUTE_STATS"))fprintf(stderr,"%s,%s,%d,%llu,%llu\n",mode.c_str(),argv[3],g,
            (unsigned long long)wide.candidates,(unsigned long long)wide.visited);
        sort(times.begin(),times.end());
        uint64_t bytes=m.stored;
        if(!split || g==48){
            uint64_t actual=0;
            for(auto& f:fs::directory_iterator(dir+"/native"))actual+=f.file_size();
            require(actual==bytes);
        }
        printf("%s,%s,%d,%d,%zu,%llu,%llu,%.0f,%.2f,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f,%ld,%llu,%llu\n",
          mode.c_str(),argv[3],g,g*chunk,m.files,(unsigned long long)m.bytes,(unsigned long long)bytes,
          g*chunk*1e6/total,drain/1000,times[times.size()/2-1],times[(99*times.size()-1)/100],times.back()/1000,
          hot.median,wide.median,wide.p99,peak(),(unsigned long long)hot.hash,(unsigned long long)wide.hash);
        fflush(stdout);
        if(g==48){
            db.reset();
            Native reopened(dir,8,Layout::Auto,routing);
            require(probe(reopened,true).hash==hot.hash && probe(reopened,false).hash==wide.hash);
        }
    }
}
