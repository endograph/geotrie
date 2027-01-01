#include "store.h"
#include "../arena/gen2/nanoflann.hpp"
#include <atomic>
#include <mutex>
#include <thread>
#include <shared_mutex>
#include <sys/resource.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif

long peak(){
    rusage r{};
    getrusage(RUSAGE_SELF,&r);
#ifdef __APPLE__
    return r.ru_maxrss;
#else
    return r.ru_maxrss*1024;
#endif
}
long rss(){
#ifdef __APPLE__
    mach_task_basic_info_data_t t{};
    mach_msg_type_number_t count=MACH_TASK_BASIC_INFO_COUNT;
    if(task_info(mach_task_self(),MACH_TASK_BASIC_INFO,(task_info_t)&t,&count)!=KERN_SUCCESS)abort();
    return t.resident_size;
#else
    long total,resident;
    FILE* f=fopen("/proc/self/statm","r");
    if(!f || fscanf(f,"%ld%ld",&total,&resident)!=2)abort();
    fclose(f);
    return resident*sysconf(_SC_PAGESIZE);
#endif
}
struct Cloud {
    vector<Point> pts;
    size_t kdtree_get_point_count() const {return pts.size();}
    double kdtree_get_pt(size_t i,size_t d) const {return d?pts[i].y:pts[i].x;}
    template<class T> bool kdtree_get_bbox(T&) const {return false;}
};
using KD=nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double,Cloud>,Cloud,2>;
Point draw(mt19937& rng,int id){return {int(rng()%Side),int(rng()%Side),id};}
int main(int argc,char** argv){
    if(argc!=6)return 2;
    string path=argv[1],name=argv[2];
    int n=stoi(argv[3]),kib=stoi(argv[4]),batches=stoi(argv[5]);
    if(n<100 || batches<10 || kib<1)return 2;
    mt19937 rng(42);
    long base=rss();
    printf("%s,%d,%d,%ld,",name.c_str(),n,kib,base);
    if(name=="nano"){
        Cloud c;
        c.pts.reserve(n);
        for(int i=0;i<n;i++)c.pts.push_back(draw(rng,i));
        KD kd(2,c,nanoflann::KDTreeSingleIndexAdaptorParams(16));
        printf("%ld,%ld,%zu,0,0,0,0,0,0,0,0,0\n",rss(),peak(),kd.usedMemory(kd)+sizeof(Point)*c.pts.capacity());
        return 0;
    }
    Kind kind=name=="hybrid"?Hybrid:name=="rtree"?Rtree:Plain;
    Store writer(path,kind,n,true,kib);
    writer.exec("BEGIN");
    for(int i=0;i<n;i++)writer.apply(draw(rng,i));
    writer.exec("COMMIT;PRAGMA wal_checkpoint(TRUNCATE)");
    // Publish the in-memory batch only after the durable commit.
    auto tree=std::move(writer.tree);
    shared_mutex gate;
    atomic<int> ready=0;
    atomic<bool> stop=false;
    thread readers[2];
    unique_ptr<Store> conn[2];
    Samples latency[2],writes;
    long counts[2]{};
    int nr=kind==Plain?0:2;
    for(int i=0;i<nr;i++){
        if(!tree)conn[i]=make_unique<Store>(path,Rtree,n,false,kib);
        latency[i].reserve(65536);
        readers[i]=thread([&,i]{
            mt19937 q(81073+i);
            mt19937 sample(73+i);
            ready++;
            while(!stop){
                Point p=draw(q,-1);
                int radius=array{1000,5000,20000}[q()%3];
                auto start=Clock::now();
                Top t(p,radius);
                if(tree){shared_lock lock(gate);tree->search(t);}
                else t=conn[i]->query(p,radius,true);
                double elapsed=us(start);
                if(t.n && t.hits[0].first>square(radius))abort();
                long j=counts[i]++;
                if(j<65536)latency[i].push_back(elapsed);
                else if(auto k=sample()%(j+1); k<65536)latency[i][k]=elapsed;
            }
        });
    }
    while(ready!=nr)this_thread::yield();
    writes.reserve(batches);
    auto begin=Clock::now();
    for(int b=0;b<batches;b++){
        array<Point,64> batch;
        for(auto& p:batch){int id=rng()%n;p=draw(rng,id);}
        auto start=Clock::now();
        writer.exec("BEGIN IMMEDIATE");
        for(auto p:batch)writer.apply(p);
        writer.exec("COMMIT");
        if(tree){
            unique_lock lock(gate);
            for(auto p:batch)tree->put(p);
        }
        writes.push_back(us(start));
    }
    double seconds=us(begin)/1e6;
    stop=true;
    for(int i=0;i<nr;i++)readers[i].join();
    long resident=rss(),high=peak();
    auto cache=[](Store& s){
        int bytes,unused;
        s.check(sqlite3_db_status(s.db,SQLITE_DBSTATUS_CACHE_USED,&bytes,&unused,0));
        return bytes;
    };
    long pages=cache(writer);
    for(auto& c:conn)if(c)pages+=cache(*c);
    auto& q=latency[0];
    q.insert(q.end(),latency[1].begin(),latency[1].end());
    writer.exec("PRAGMA wal_checkpoint(TRUNCATE)");
    // Check final nearest results against a sequential scan after sampling RSS.
    writer.tree=std::move(tree);
    if(nr){
        vector<Top> truth;
        for(int i=0;i<16;i++)truth.emplace_back(draw(rng,-1),20000);
        auto all=writer.prepare("SELECT id,x,y FROM p");
        int rows=0;
        writer.rows(all,[&](Point p){++rows;for(auto& t:truth)t.add(p);});
        sqlite3_finalize(all);
        if(rows!=n)abort();
        for(auto& t:truth)if(!(writer.query(t.q,20000,true)==t))abort();
    }
    printf("%ld,%ld,%zu,%ld,%lld,%.0f,%.0f,%.2f,%.2f,%.3f,%.3f\n",
        resident,high,writer.tree?writer.tree->bytes():0,pages,(long long)filesystem::file_size(path),
        batches*64./seconds,(counts[0]+counts[1])/seconds,pct(writes,.5),pct(writes,.99),
        nr?pct(q,.5):0,nr?pct(q,.99):0);
}
