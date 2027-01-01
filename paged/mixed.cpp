#include "mixed.h"
#include "../mutable/memory.h"
#include <chrono>
#include <filesystem>
using namespace paged;
using Clock=chrono::steady_clock;
double elapsed(Clock::time_point start){return chrono::duration<double,micro>(Clock::now()-start).count();}
double pct(vector<double>& v,int p){
    if(v.empty())return 0;
    sort(v.begin(),v.end());return v[(v.size()*p-1)/100];
}
uint64_t probes(Mixed& engine,bool hot,int count,vector<double>& times){
    mt19937 rng(81073);
    uint64_t hash=0;
    Stats s;
    for(int i=0;i<count;i++){
        auto coord=[&](){return hot?Side/4+int(rng()%8192):int(rng()%Side);};
        Top t({coord(),coord(),0},array{1000,5000,20000}[rng()%3]);
        auto begin=Clock::now();
        engine.search(t,s);
        times.push_back(elapsed(begin));
        hash=hash*31+t.n;
        for(int k=0;k<t.n;k++)hash=hash*71+t.hits[k].first*19+t.hits[k].second;
    }
    return hash;
}
int main(int argc,char** argv){
    if(argc!=4 && argc!=5)return 2;
    string dir=argv[1],db=dir+"/changes.db";
    require(!filesystem::exists(db));
    bool interleave=argc==5 && string(argv[4])=="interleave";
    bool report=argc==5 && !interleave;
    unsigned trigger=report?stoul(argv[4]):0;
    unsigned delay=report && getenv("GT_QUIET")?32:0;
    bool waves=getenv("GT_WAVES");
    int rounds=stoi(argv[2]);
    mt19937 rng(42),q(81073);
    auto m=make_unique<Mixed>(dir,32768,64,stoi(argv[3]),trigger,delay);
    puts("phase,updates,evictions,rss_B,peak_B,db_B,peak_db_wal_B,writes_s,batch_p50_us,batch_p99_us,global_p50_us,global_p99_us,hot_p50_us,hot_p99_us,global_hash,hot_hash,view_hits");
    uint64_t lastA=0,lastB=0;
    long long disk=0;
    uint64_t mixedHash=0;
    for(int r=0;r<=rounds+1;r++){
        vector<double> writes,global,hot,stream;
        auto wall=Clock::now();
        double total=0;
        if(r==rounds+1){
            m.reset();
            auto start=Clock::now();
            m=make_unique<Mixed>(dir,32768,64,stoi(argv[3]),trigger,delay);
            fprintf(stderr,"reopen %.2f us\n",elapsed(start));
        }else if(r){
            for(int b=0;b<1000;b++){
                array<Point,64> batch;
                for(int j=0;j<64;j++){
                    int id=(j%2==0)?int(rng()%m->baseCount):int(rng()%8192);
                    auto axis=[&](){return j%2?Side/4+int(rng()%8192):int(rng()%Side);};
                    if(waves){
                        // A new population per wave settles in one of four patches.
                        int wave=(r-1)*4+b/250;
                        int base=Side/4+wave*16384;
                        batch[j]={base+int(rng()%8192),base+int(rng()%8192),wave*16000+(b%250)*64+j};
                    }else batch[j]={axis(),axis(),id};
                }
                auto start=Clock::now();
                m->apply(batch);
                writes.push_back(elapsed(start));total+=writes.back();
                if(interleave){
                    for(int j=0;j<16;j++){
                        auto axis=[&](){return Side/4+int(q()%8192);};
                        Top t({axis(),axis(),0},array{1000,5000,20000}[q()%3]);
                        Stats stats;
                        auto t0=Clock::now();m->search(t,stats);
                        stream.push_back(elapsed(t0));
                        mixedHash=mixedHash*31+t.n;
                        for(int k=0;k<t.n;k++)mixedHash=mixedHash*71+t.hits[k].first*19+t.hits[k].second;
                    }
                }
                disk=max<long long>(disk,filesystem::file_size(db)+filesystem::file_size(db+"-wal"));
            }
        }
        auto start=Clock::now();m->checkpoint();total+=elapsed(start);
        if(!stream.empty()){
            double seconds=elapsed(wall)/1e6;
            fprintf(stderr,"%s,%d,%.0f,%.0f,%.3f,%.3f,%llu\n",argv[3],r*64000,64000/seconds,16000/seconds,pct(stream,50),pct(stream,99),(unsigned long long)mixedHash);
        }
        m->viewHits=0;
        auto a=probes(*m,false,1000,global),b=probes(*m,true,1000,hot);
        if(r==rounds+1)require(a==lastA && b==lastB);
        lastA=a;lastB=b;
        printf("%s,%d,%ld,%ld,%ld,%lld,%lld,%.0f,%.2f,%.2f,%.3f,%.3f,%.3f,%.3f,%llu,%llu,%ld\n",
            r>rounds?"reopen":"live",min(r,rounds)*64000,m->evictions,rss(),peak(),
            (long long)filesystem::file_size(db),disk,writes.size()*64e6/total,pct(writes,50),pct(writes,99),
            pct(global,50),pct(global,99),pct(hot,50),pct(hot,99),(unsigned long long)a,(unsigned long long)b,m->viewHits);
        if(report){
            auto c=m->counts();
            fprintf(stderr,"%u,%s,%d,%ld,%ld,%ld,%ld,%ld,%ld\n",trigger,r>rounds?"reopen":"live",min(r,rounds)*64000,
                m->merges,m->retired,m->rewritten,c[0],c[1],c[2]);
        }
        fflush(stdout);
    }
}
