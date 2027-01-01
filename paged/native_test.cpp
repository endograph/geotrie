#include "storage.h"
#include <sys/wait.h>
#include <atomic>
using namespace paged;
// Journals as a power cut can leave them, and journals that were damaged later.
// The first kind must open with every acknowledged batch. The second must not open.
static int journals(const string& src,const string& root){
    using namespace native_detail;
    int cases=0;
    fs::create_directory(root);
    for(auto layout:{Layout::Full,Layout::Tiered,Layout::Bounded}){
        // Two acknowledged batches, then `rows` more. cut edits the journal and says if it must open.
        auto attempt=[&](int rows,bool keep,auto cut){
            string dir=root+"/"+to_string(cases++);
            fs::create_directory(dir);
            for(int i=0;i<4;i++)fs::create_hard_link(path(src,i),path(dir,i));
            vector<Point> last;
            for(int i=0;i<rows;i++)last.push_back({Side-1,Side-1-i,2000000+i});
            auto pid=fork();require(pid>=0);
            if(!pid){
                Native db(dir,2,layout);
                db.apply(array{Point{3,3,1000000}});db.apply(array{Point{5,5,1000001}});
                db.apply(last);
                _exit(0);
            }
            int status;require(waitpid(pid,&status,0)==pid && status==0);
            string log=dir+"/native/log-1";
            off_t start=2*(sizeof(Record)+sizeof(Point)),end=start+sizeof(Record)+rows*sizeof(Point);
            require(off_t(fs::file_size(log))==end);
            {
                File f(log,O_RDWR);
                cut(f,start,end,dir);
            }
            auto damaged=fs::file_size(log);
            auto verify=[&]{
                Native db(dir,2);
                Stats stats;
                for(auto p:{Point{3,3,1000000},Point{5,5,1000001}}){
                    Top t({p.x,p.y,0},0);db.search(t,stats);
                    bool found=false;for(int i=0;i<t.n;i++)found|=t.hits[i].second==p.id;
                    require(found);
                }
                Top t({Side-1,Side-1,0},0);db.search(t,stats);
                for(int i=0;i<t.n;i++)require(t.hits[i].second!=2000000);
                db.apply(array{Point{7,7,1000002}});
            };
            if(keep){
                verify();
                require(off_t(fs::file_size(log))==start+off_t(sizeof(Record)+sizeof(Point)));
                verify(); // The dropped tail stays dropped.
            }else{
                bool refused=false;
                try{Native db(dir,2);}catch(const runtime_error&){refused=true;}
                require(refused && fs::file_size(log)==damaged);
            }
        };
        auto zero=[](File& f,off_t from,off_t to){
            vector<char> z(to-from);
            require(pwrite(f.fd,z.data(),z.size(),from)==ssize_t(z.size()));
        };
        auto flip=[](File& f,off_t at){
            char c;f.readAt(&c,1,at);c^=1;require(pwrite(f.fd,&c,1,at)==1);
        };
        // The record lies in sectors 0 to 3, starting at byte 56. Any of them may be missing.
        for(int lost=1;lost<16;lost++)attempt(150,true,[&](File& f,off_t start,off_t end,const string&){
            for(int i=0;i<4;i++)if(lost>>i&1)zero(f,max<off_t>(start,i*512),min<off_t>(end,(i+1)*512));
        });
        for(int rows:{1,4,150})for(int landed:{0,16}) // Nothing, or only the header.
            attempt(rows,true,[&](File& f,off_t start,off_t end,const string&){zero(f,start+landed,end);});
        for(int left:{1,15,16,40})attempt(4,true,[&](File& f,off_t start,off_t,const string&){
            require(ftruncate(f.fd,start+left)==0);
        });
        // Bytes that are wrong, not missing.
        for(int at:{0,20,1000})attempt(150,false,[&](File& f,off_t start,off_t,const string&){flip(f,start+at);});
        // Anything wrong before the last record, even a zeroed one.
        attempt(4,false,[&](File& f,off_t,off_t,const string&){flip(f,20);});
        attempt(4,false,[&](File& f,off_t,off_t,const string&){zero(f,0,28);});
        attempt(150,false,[&](File& f,off_t start,off_t,const string&){zero(f,0,start);});
        // A newer journal means all of this one was acknowledged.
        for(bool cut:{false,true})attempt(4,false,[&](File& f,off_t start,off_t end,const string& dir){
            if(cut)require(ftruncate(f.fd,end-1)==0);
            else zero(f,start,end);
            File(dir+"/native/log-2",O_CREAT|O_EXCL|O_WRONLY);
        });
    }
    return cases;
}
int main(int argc,char** argv){
    require(argc==2);
    bool bounded=getenv("BOUNDED")!=nullptr;
    auto routing=getenv("ROUTED")?Routing::Cells:Routing::Off;
    string root=argv[1],src=root+"/source",dest=root+"/copy",back=root+"/return";
    fs::create_directory(src);
    build(src,4);
    vector<Point> live;
    for(int i=0;i<4;i++){
        Shard s(src,i,1);
        Stats stats;
        for(unsigned j=0;j<s.h.pages;j++){
            auto& page=s.load(j,stats);
            for(unsigned k=0;k<page.count;k++)live.push_back(page.rows[k]);
        }
    }
    int n=live.size(),checks=0;
    live.resize(n+1024,{-1,0,0});
    auto check=[&](auto& db,Point q,int radius){
        Top got(q,radius),ref(q,radius);
        Stats stats;db.search(got,stats);
        for(auto p:live)if(p.x>=0)ref.add(p);
        require(got==ref);checks++;
    };
    auto note=[&](auto& rows){for(auto p:rows)live.at(p.id)=p;};
    array<Point,4> rows={Point{-1,0,0},Point{0,0,n},Point{Side-1,Side-1,1},Point{0,0,2}};
    {
        Mixed db(src,4,1,4,1);
        for(auto p:rows)db.apply(array{p});
        db.apply(array{Point{Side/2,0,n}});
        note(rows);live[n]={Side/2,0,n};
    }
    bool conflict=false;
    try{Native wrong(src);}catch(const runtime_error&){conflict=true;}
    require(conflict && !fs::exists(src+"/native"));
    copyStore(src,dest,Backend::Native,bounded?Layout::Bounded:Layout::Auto);
    bool refused=false;
    try{Storage wrong(dest);}catch(const runtime_error&){refused=true;}
    require(refused);
    mt19937 rng(42);
    {
        Native db(dest,2,Layout::Auto,routing);
        for(Point p:live)if(p.x>=0 && p.id<50)check(db,p,0);
        check(db,live[n],0);
        for(int i=0;i<600;i++){
            array<Point,64> batch;
            for(auto& p:batch){
                p={int(rng()%Side),int(rng()%Side),int(rng()%live.size())};
                if(rng()%6==0)p.x=-1;
                if(rng()%5==0)p.x=p.y=0;
            }
            db.apply(batch);note(batch);
            if(i%113==0)db.checkpoint();
            check(db,{0,0,0},0);
            check(db,{int(rng()%Side),int(rng()%Side),0},Side*2);
            if(batch.back().x>=0)check(db,batch.back(),0);
        }
        db.checkpoint();
    }
    // A committed batch survives process exit. An incomplete next header is ignored.
    auto pid=fork();require(pid>=0);
    if(!pid){Native db(dest,2,Layout::Auto,routing);db.apply(rows);_exit(0);}
    int status;
    require(waitpid(pid,&status,0)==pid && status==0);note(rows);
    // Model a crash during the merge: both the frozen and newer logs survive.
    auto runs=bounded?native_detail::loadParts(dest+"/native"):native_detail::restore(dest+"/native");
    uint64_t epoch=runs.front()->h.epoch;
    // Simulate a new immutable run written before the manifest switch and
    // a retired journal left behind after the previous switch.
    auto runFile=[&](uint64_t gen){
        return bounded?native_detail::part(dest+"/native",gen,runs.front()->level)
                      :native_detail::runPath(dest+"/native",gen);
    };
    string orphan=runFile(epoch+1);
    fs::copy_file(runFile(epoch),orphan);
    runs.clear();
    native_detail::File(dest+"/native/log-"+to_string(epoch),O_CREAT|O_EXCL|O_WRONLY);
    {
        native_detail::File log(dest+"/native/log-"+to_string(epoch+2),O_CREAT|O_EXCL|O_WRONLY);
        array<Point,2> second={Point{17,17,n+17},Point{-1,0,n+18}};
        native_detail::Record r{0x47544c01,2,~2u,native_detail::checksum(second)};
        log.writeAll(&r,sizeof(r));log.writeAll(second.data(),2*sizeof(Point));
        log.writeAll(&r,sizeof(r));log.writeAll("torn",4);
        log.sync();note(second);
    }
    {
        Native db(dest,2,Layout::Auto,routing);
        check(db,{0,0,0},0);check(db,{Side-1,Side-1,0},0);check(db,{17,17,0},0);
        Point l{55555,55555,n+10},r{55556,55555,n+11};
        db.apply(array{l,r});
        atomic<bool> ready=false;
        thread reader([&]{
            ready=true;
            for(int i=0;i<1000;i++){
                Stats s;Top t({55555,55555,0},1);db.search(t,s);
                require(t.n==2 && t.hits[0].first==0 && t.hits[1].first==1);
                require(t.hits[0].second!=t.hits[1].second);
            }
        });
        while(!ready)this_thread::yield();
        for(int i=0;i<200;i++){
            swap(l.id,r.id);
            db.apply(array{l,r});
            if(i%20==0)db.checkpoint();
        }
        reader.join();live[l.id]=l;live[r.id]=r;
    }
    // A newer tombstone or move must mask every older run even before folding.
    {
        Native db(dest,2,Layout::Auto,routing);
        for(int i=0;i<8;i++){
            array<Point,2> batch={Point{i%2?-1:42,42,n+27},Point{Side-1-i,15,n+29}};
            db.apply(batch);note(batch);db.checkpoint();
            check(db,{42,42,0},0);check(db,{Side-1,15,0},20);
        }
        if(!bounded)require(db.metrics().files>1);
        if(bounded){
            // Cross multiple four-way merges before draining.
            array<Point,256> batch;
            for(int j=0;j<1024;j++){
                for(auto& p:batch)p={int(rng()%Side),int(rng()%Side),int(rng()%live.size())};
                batch.back()={j%2?-1:42,42,n+27};
                db.apply(batch);note(batch);
                if(j%32==0)check(db,{42,42,0},0);
            }
            db.checkpoint(Checkpoint::Consolidate);
            require(db.metrics().files==1);
        }
        vector<bool> seen(live.size());
        db.eachOverride([&](Point p){
            require(!seen.at(p.id));seen[p.id]=true;
            require(live[p.id].x==p.x && (p.x<0 || live[p.id].y==p.y));
        });
        require(seen[n+27] && seen[n+29]);
    }
    copyStore(dest,back,Backend::SQLite);
    {
        Storage db(back);
        for(int j=0;j<500;j++)check(db,{int(rng()%Side),int(rng()%Side),0},Side*2);
        check(db,{0,0,0},0);check(db,live[n+10],1);
    }
    if(bounded){
        string high=root+"/high";fs::create_directory(high);
        for(int i=0;i<4;i++)fs::create_hard_link(path(src,i),path(high,i));
        {
            auto child=fork();require(child>=0);
            if(!child){
                Storage db(high,Backend::Native,2,Layout::Bounded,routing);
                db.apply(array{Point{1,2,65535},Point{1,2,65536},Point{1,2,INT_MAX}});
                db.checkpoint();
                db.apply(array{Point{-1,0,65536},Point{Side-17,Side-9,INT_MAX}});
                db.checkpoint();
                _exit(0); // No destructor or subsequent consolidation.
            }
            require(waitpid(child,&status,0)==child && status==0);
            require(native_detail::loadParts(high+"/native").size()==2);
            for(auto& f:fs::directory_iterator(high+"/native"))
                require(!f.path().filename().string().starts_with("log-"));
        }
        Native db(high,2,Layout::Auto,routing);
        Top got({1,2,0},0);Stats stats;db.search(got,stats);
        require(got.n==1 && got.hits[0].second==65535);
        // The newer file contains only a deletion and a move to the last cell.
        // Both must suppress old rows even if routing skips its spatial data.
        require(stats.candidates==2 && stats.visited==(routing==Routing::Cells?1:2));
        Top moved({Side-17,Side-9,0},0);db.search(moved,stats);
        require(moved.n==1 && moved.hits[0].second==INT_MAX);
        db.checkpoint();
        require(db.metrics().files==2);
        db.checkpoint(Checkpoint::Consolidate);
        require(db.metrics().files==1);
        auto before=db.metrics().bytes;
        db.checkpoint(Checkpoint::Consolidate);
        require(db.metrics().bytes==before);
        Top after({1,2,0},0);db.search(after,stats);require(after==got);
    }
    string legacy=root+"/legacy";fs::create_directory(legacy);
    for(int i=0;i<4;i++)fs::create_hard_link(path(src,i),path(legacy,i));
    {Native full(legacy,2,Layout::Full);full.apply(rows);full.checkpoint();}
    {Native db(legacy,2);db.apply(rows);db.checkpoint();}
    require(native_detail::Segment(legacy+"/native/segment").h.count==4);
    int cut=journals(src,root+"/journals");
    printf("%d scan comparisons, 1000 concurrent reads and %d journal endings passed\n",checks,cut);
}
