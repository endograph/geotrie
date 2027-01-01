#include "store.h"
struct Step {Point p; int op;};
struct Trace {
    vector<Point> initial,final;
    vector<Step> ops;
    vector<pair<Point,int>> queries;
    Trace(int n,int batches,int batch,int mode,int seed) {
        mt19937 rng(seed);
        auto draw=[&](int id) {
            int x=rng()%Side,y=rng()%Side;
            if(mode==1 && rng()%10) {
                int c=rng()%16;
                x=(c%4)*Side/4+Side/8+int(rng()%40000)-20000;
                y=(c/4)*Side/4+Side/8+int(rng()%40000)-20000;
            }
            return Point{x,y,id};
        };
        for(int i=0;i<n;++i) initial.push_back(draw(i));
        final=initial;
        vector<int> free;
        for(int i=0;i<batches;++i) {
            for(int j=0;j<batch;++j) {
                int id;
                do {id=rng()%n;} while(final[id].x<0);
                int op=0;
                if(ops.size()%10==8) {op=1; free.push_back(id);}
                if(ops.size()%10==9) {op=2;id=free.back();free.pop_back();}
                Point p=final[id];
                if(op==1) p.x=-1;
                else if(op==2 || mode==2) p=draw(id);
                else {
                    p.x=clamp(p.x+int(rng()%601)-300,0,Side-1);
                    p.y=clamp(p.y+int(rng()%601)-300,0,Side-1);
                }
                final[id]=p;ops.push_back({p,op});
            }
            for(int j=0;j<max(1,batch/4);++j)
                queries.emplace_back(draw(-1),array{1000,5000,20000}[rng()%3]);
        }
    }
};
void require(bool ok){if(!ok) throw runtime_error("incorrect results");}
Top scan(const vector<Point>& state,Point q,int radius) {
    Top t(q,radius); for(Point p:state) if(p.x>=0)t.add(p); return t;
}
void trial(const string& path,Kind kind,const Trace& trace,vector<pair<bool,Top>>& expected,
           int n,int batch,int mode,int seed) {
    Samples txn,ops[3],read,ordered;
    uintmax_t peak=0;
    size_t extra=0;
    double build,checkpoint;
    auto start=Clock::now();
    size_t qi=0;
    {
        Store s(path,kind,n,true);
        s.exec("BEGIN IMMEDIATE");
        for(auto p:trace.initial) s.apply(p);
        s.exec("COMMIT; PRAGMA wal_checkpoint(TRUNCATE)");
        build=us(start);
        auto state=trace.initial;
        auto sampleDisk=[&]{
            peak=max(peak,filesystem::file_size(path)+filesystem::file_size(path+"-wal"));
        };
        for(size_t i=0;i<trace.ops.size();i+=batch) {
            start=Clock::now();
            s.exec("BEGIN IMMEDIATE");
            for(int j=0;j<batch;++j) {
                auto [p,op]=trace.ops[i+j];
                auto t=Clock::now(); s.apply(p); double elapsed=us(t);
                ops[op].push_back(elapsed);
            }
            s.exec("COMMIT");
            txn.push_back(us(start));
            sampleDisk();
            for(int j=0;j<batch;++j) {
                auto p=trace.ops[i+j].p;
                state[p.id]=p;
            }
            for(int j=0;j<max(1,batch/4);++j,++qi) {
                auto [q,r]=trace.queries[qi];
                if(kind==Plain && qi%101!=0)continue;
                start=Clock::now();Top got=s.query(q,r); double elapsed=us(start);
                read.push_back(elapsed);
                if(kind==Rtree) {
                    start=Clock::now();auto alt=s.query(q,r,true);
                    ordered.push_back(us(start));require(got==alt);
                }
                if(kind!=Plain) {
                    auto& [ready,answer]=expected.at(qi);
                    if(ready)require(got==answer);
                    else {answer=got;ready=true;}
                }
                if(qi%101==0)require(got==scan(state,q,r));
            }
        }
        start=Clock::now();s.exec("PRAGMA wal_checkpoint(TRUNCATE)");
        checkpoint=us(start);
        if(s.tree)extra=s.tree->bytes();
    }
    start=Clock::now();
    Store reopened(path,kind,n,false);
    auto [q,r]=trace.queries.back();
    Top first=reopened.query(q,r);
    double reopen=us(start);
    require(first==scan(trace.final,q,r));
    int count=0;
    auto all=reopened.prepare("SELECT id,x,y FROM p");
    reopened.rows(all,[&](Point p){
        auto v=trace.final.at(p.id);require(v.x==p.x && v.y==p.y);++count;
    });
    sqlite3_finalize(all);
    require(count==count_if(trace.final.begin(),trace.final.end(),[](Point p){return p.x>=0;}));
    for(int i=0;i<20;++i) {
        auto p=trace.final.at(i);
        require(reopened.query(p,0)==scan(trace.final,p,0));
    }
    double total=checkpoint;
    for(auto x:txn)total+=x;
    printf("%s,%s,%d,%d,%d,%.2f,%.2f,%.2f,%.2f,%.1f,%.2f,%.2f",
           array{"plain","hybrid","rtree"}[kind],array{"local","cluster","jump"}[mode],
           seed,n,batch,build/1000,reopen/1000,double(filesystem::file_size(path))/n,
           double(peak)/n,double(extra)/n,trace.ops.size()*1e6/total,checkpoint/1000);
    for(auto* s:{&txn,&ops[0],&ops[1],&ops[2],&read})
        printf(",%.3f,%.3f",pct(*s,.50),pct(*s,.99));
    if(ordered.empty()) printf(",,");
    else printf(",%.3f,%.3f",pct(ordered,.5),pct(ordered,.99));
    puts("");fflush(stdout);
}
int main(int argc,char** argv) {
    if(argc!=5)return 2;
    int n=stoi(argv[2]),batch=stoi(argv[3]),batches=stoi(argv[4]);
    require(n>=100 && batch>0 && batches>=10 && batch*batches%10==0);
    printf("engine,shape,seed,n,batch,build_ms,reopen_ms,disk_Bpp,peak_db_wal_Bpp,tree_Bpp,writes_s,checkpoint_ms");
    for(auto name:{"txn","move","delete","insert","query"})printf(",%s_p50_us,%s_p99_us",name,name);
    puts(",ordered_p50_us,ordered_p99_us");
    for(int mode=0;mode<3;++mode)for(int rep=0;rep<3;++rep) {
        int seed=array{42,73,81073}[rep];
        Trace trace(n,batches,batch,mode,seed);
        vector<pair<bool,Top>> expected;
        // Reserve all query outputs before timing to keep trial order interchangeable.
        expected.resize(trace.queries.size(),{false,Top({},0)});
        for(int i=0;i<3;++i) {
            Kind k=Kind((i+rep+mode)%3);
            auto path=string(argv[1])+"/test.db";
            trial(path,k,trace,expected,n,batch,mode,seed);
            filesystem::remove(path);
        }
    }
}
