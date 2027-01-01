#pragma once
#include "engine.h"
#include <filesystem>
#include <shared_mutex>
#include <condition_variable>
#include <thread>
#include <span>
#include <sys/file.h>
#include <cerrno>
#include <climits>
#include <cstring>
#include <mutex>

namespace paged {
namespace fs=std::filesystem;
namespace native_detail {
struct File {
    int fd;
    File(const string& path,int flags):fd(open(path.c_str(),flags,0600)){
        if(fd<0)throw system_error(errno,generic_category(),path);
    }
    ~File(){close(fd);}
    File(const File&)=delete;
    void sync(){if(fsync(fd))throw system_error(errno,generic_category(),"fsync");}
    void writeAll(const void* src,size_t n){
        auto p=static_cast<const char*>(src);
        while(n){
            auto k=write(fd,p,n);
            if(k<0 && errno==EINTR)continue;
            require(k>0);n-=k;p+=k;
        }
    }
    void readAt(void* dst,size_t n,off_t offset)const{
        auto p=static_cast<char*>(dst);
        while(n){
            auto k=pread(fd,p,n,offset);
            if(k<0 && errno==EINTR)continue;
            require(k>0);n-=k;p+=k;offset+=k;
        }
    }
};
inline uint32_t checksum(span<const Point> rows){
    uint32_t h=2166136261u;
    for(auto b:as_bytes(rows))h=(h^to_integer<unsigned char>(b))*16777619u;
    return h;
}
struct Record {
    uint32_t magic,count,inverse,sum;
    bool valid()const{return magic==0x47544c01 && count==~inverse && count>0 && count<=1048576;}
};
// Was the record at pos never fully written? After a power cut a file can have its new
// length while some 512-byte sectors are still zero, or hold the header but not the rows,
// which are written after it. Any other damage is corruption. The caller checks that
// nothing was acknowledged after this journal.
inline bool torn(const File& input,off_t pos,off_t len,const Record& r){
    off_t size=sizeof(r);
    if(r.valid())size+=sizeof(Point)*off_t(r.count);
    if(r.valid()?pos+size!=len:len-pos>off_t(sizeof(r)+sizeof(Point)*1048576))return false;
    vector<char> tail(len-pos);
    input.readAt(tail.data(),tail.size(),pos);
    bool hole=false;
    for(off_t i=r.valid()?pos+sizeof(r):pos;i<pos+size;){
        off_t end=min(len,(i/512+1)*512);
        hole|=all_of(tail.begin()+(i-pos),tail.begin()+(end-pos),[](char c){return !c;});
        i=end;
    }
    if(!hole)return false;
    // A whole record further on was written after this one was acknowledged.
    if(!r.valid())for(size_t i=4;i+sizeof(r)<=tail.size();i+=4){
        Record next;
        memcpy(&next,&tail[i],sizeof(next));
        if(!next.valid() || (tail.size()-i-sizeof(next))/sizeof(Point)<next.count)continue;
        vector<Point> rows(next.count);
        memcpy(rows.data(),&tail[i+sizeof(next)],rows.size()*sizeof(Point));
        if(checksum(rows)==next.sum)return false;
    }
    return true;
}
struct Header {uint64_t magic,epoch,count;};
constexpr uint64_t version=0x47544e4154495601ULL;
struct Grid {
    int grid;
    int key(Point p)const{
        if(p.x<0)return -1;
        int w=Side/2/grid;
        return ((p.x>=Side/2)+2*(p.y>=Side/2))*grid*grid+(p.y/w%grid)*grid+p.x/w%grid;
    }
    auto order(Point p)const{return pair(key(p),p.id);}
};
// Fixed arrays. A record is linked into a cell bucket and located by ID.
struct Table {
    struct Entry {Point p;int prev,next;};
    vector<Entry> rows;
    vector<int> ids,heads;
    int mask;
    Grid grid;
    mutable shared_mutex gate;
    Table(int capacity,Grid g):ids(2*capacity,-1),heads(capacity,-1),mask(capacity-1),grid(g){
        rows.reserve(capacity);
    }
    int index(int id)const{
        unsigned j=uint32_t(id)*2654435761u >> 12;
        j=(j^uint32_t(id))&(ids.size()-1);
        while(ids[j]>=0 && rows[ids[j]].p.id!=id)j=(j+1)&(ids.size()-1);
        return j;
    }
    bool contains(int id)const{return ids[index(id)]>=0;}
    void put(Point p){
        int& i=ids[index(p.id)];
        if(i>=0){
            auto& old=rows[i];
            if(old.prev<0)heads[grid.key(old.p)&mask]=old.next;
            else rows[old.prev].next=old.next;
            if(old.next>=0)rows[old.next].prev=old.prev;
        }else{
            require(rows.size()<heads.size());
            i=rows.size();rows.emplace_back();
        }
        int& head=heads[grid.key(p)&mask];
        rows[i]={p,-1,head};
        if(head>=0)rows[head].prev=i;
        head=i;
    }
    template<class F> void each(int key,F emit)const{
        for(int i=heads[key&mask];i>=0;i=rows[i].next)
            if(grid.key(rows[i].p)==key)emit(rows[i].p);
    }
};
// Layout: header, cell-ordered rows (including tombstones), then sorted IDs.
struct Segment {
    File file;
    Header h{};
    explicit Segment(const string& path):file(path,O_RDONLY){
        file.readAt(&h,sizeof(h),0);
        auto bytes=lseek(file.fd,0,SEEK_END);
        require(h.magic==version && bytes>=off_t(sizeof(h)) &&
            h.count<=uint64_t(INT_MAX)+1 && uint64_t(bytes)==sizeof(h)+16*h.count);
    }
    template<class T> off_t offset(size_t i)const{
        return sizeof(h)+(sizeof(T)==sizeof(int)?sizeof(Point)*h.count:0)+i*sizeof(T);
    }
    // Per-search cursors. The merge reads consecutive blocks without mapping the file.
    template<class T> struct Cursor {
        const Segment* s;
        size_t pos=0,first=SIZE_MAX;
        T data[256];
        explicit Cursor(const Segment* s):s(s){}
        bool more()const{return s && pos<s->h.count;}
        T get(){
            if(pos<first || pos-first>=256){
                first=pos/256*256;
                s->file.readAt(data,min<uint64_t>(256,s->h.count-first)*sizeof(T),s->offset<T>(first));
            }
            return data[pos-first];
        }
        template<class F> void seek(F before,size_t low=0,size_t high=SIZE_MAX){
            if(high==SIZE_MAX)high=s?s->h.count:0;
            while(low<high){
                pos=(low+high)/2;
                if(before(get()))low=pos+1;
                else high=pos;
            }
            pos=low;
        }
    };
};
template<class T> struct Buffer {
    File& out;
    T data[1024];
    size_t n=0;
    explicit Buffer(File& f):out(f){}
    void flush(){out.writeAll(data,n*sizeof(T));n=0;}
    void add(T v){data[n++]=v;if(n==1024)flush();}
};
inline void merge(const string& temp,uint64_t epoch,const Segment* old,const Table& frozen){
    File out(temp,O_CREAT|O_TRUNC|O_WRONLY);
    Header h{version,epoch,0};
    out.writeAll(&h,sizeof(h));
    vector<Point> v;
    v.reserve(frozen.rows.size());
    for(auto& e:frozen.rows)v.push_back(e.p);
    auto less=[&](Point a,Point b){return frozen.grid.order(a)<frozen.grid.order(b);};
    sort(v.begin(),v.end(),less);
    Segment::Cursor<Point> prior(old);
    Buffer<Point> rows(out);
    auto it=v.begin();
    while(prior.more()){
        Point p=prior.get();prior.pos++;
        if(frozen.contains(p.id))continue;
        while(it!=v.end() && less(*it,p))rows.add(*it++);
        rows.add(p);++h.count;
    }
    while(it!=v.end())rows.add(*it++);
    rows.flush();
    h.count+=v.size();
    sort(v.begin(),v.end(),[](Point a,Point b){return a.id<b.id;});
    Segment::Cursor<int> ids(old);
    Buffer<int> ordered(out);
    it=v.begin();
    while(ids.more()){
        int id=ids.get();ids.pos++;
        if(frozen.contains(id))continue;
        while(it!=v.end() && it->id<id)ordered.add((it++)->id);
        ordered.add(id);
    }
    while(it!=v.end())ordered.add((it++)->id);
    ordered.flush();
    require(lseek(out.fd,0,SEEK_SET)==0);
    out.writeAll(&h,sizeof(h));out.sync();
}
}
}
#include "tiers.h"
#include "bounded.h"
namespace paged {
enum class Routing { Off, Cells };
enum class Checkpoint { Flush, Consolidate };
enum class Layout { Auto, Full, Tiered, Bounded };
class Native {
    using Runs=native_detail::Runs;
    shared_ptr<const Runs> runs;
    bool tiered=false,bounded=false,routed=false;
    uint64_t outputBytes=0,flushes=0;

    using Table=native_detail::Table;
    using Segment=native_detail::Segment;
    using File=native_detail::File;
    using Record=native_detail::Record;
    static string openDirectory(const string& root){
        if(fs::exists(root+"/changes.db"))
            throw runtime_error("SQLite data present: use the offline copy tool");
        auto name=root+"/native";
        fs::create_directory(name);
        File(root,O_RDONLY).sync(); // Or a power cut could lose native/ and every journal in it.
        return name;
    }
    string dir;
    File directory;
    unique_ptr<Shard> base[4];
    struct View {
        mutex lock;
        uint64_t epoch=0;
        int key=-1,previous=-1;
        size_t size=0;
        Point points[2048];
    };
    unique_ptr<View[]> views;
    size_t viewCount;
    mutex pages[4],writer,state;
    native_detail::Grid grid{};
    int capacity;
    size_t logged=0;
    shared_ptr<Table> active,frozen;
    shared_ptr<Segment> segment;
    unique_ptr<File> log;
    uint64_t epoch=0;
    condition_variable cv;
    bool stop=false,poisoned=false;
    exception_ptr failure;
    thread worker;

    string journal(uint64_t gen)const{return dir+"/log-"+to_string(gen);}
    void replay(File& input){
        off_t len=lseek(input.fd,0,SEEK_END),pos=0;
        require(len>=0);
        // A batch is synced before the next one starts. Only the last record of the
        // newest journal can be unacknowledged, so nothing else may be dropped.
        bool newest=!fs::exists(journal(epoch+1));
        while(len-pos>=off_t(sizeof(Record))){
            Record r;
            input.readAt(&r,sizeof(r),pos);
            if(r.valid()){
                off_t size=sizeof(Point)*r.count;
                if(len-pos<off_t(sizeof(r))+size)break;
                vector<Point> batch(r.count);
                input.readAt(batch.data(),size,pos+sizeof(r));
                if(native_detail::checksum(batch)==r.sum){
                    for(auto p:batch)active->put(p);
                    logged+=r.count;
                    pos+=sizeof(r)+size;
                    continue;
                }
            }
            require(native_detail::torn(input,pos,len,r));
            break;
        }
        if(pos!=len){require(newest);require(ftruncate(input.fd,pos)==0);input.sync();}
    }
    void check(){
        if(failure)rethrow_exception(failure);
        require(!poisoned);
    }
#include "bounded.inc"
    void publish(const Table& source,const Segment* old,uint64_t generation){
        if(bounded)return flushPart(source,generation);
        string tmp=dir+"/building";
        if(tiered){
            using namespace native_detail;
            auto prior=runs;
            size_t n=0;
            while(n<prior->size() && prior->at(n)->level==n)++n;
            require(n<64);
            fold(tmp,generation,*prior,n,source);
            auto path=runPath(dir,generation);
            require(rename(tmp.c_str(),path.c_str())==0);
            directory.sync();
            auto next=make_shared<Runs>(prior->begin()+n,prior->end());
            auto first=make_shared<Run>(path,n);
            next->insert(next->begin(),first);
            Manifest manifest;
            manifest.epoch=generation;
            for(auto& r:*next)manifest.levels[r->level]=r->h.epoch;
            {
                File f(tmp,O_CREAT|O_TRUNC|O_WRONLY);
                f.writeAll(&manifest,sizeof(manifest));f.sync();
            }
            require(rename(tmp.c_str(),(dir+"/segment").c_str())==0);
            directory.sync();
            require(unlink(journal(generation).c_str())==0);
            for(size_t i=0;i<n;i++)fs::remove(runPath(dir,prior->at(i)->h.epoch));
            lock_guard lock(state);
            outputBytes+=sizeof(manifest)+2*sizeof(native_detail::Header)+first->h.count*16;
            ++flushes;
            runs=next;
            frozen.reset();
            cv.notify_all();
            return;
        }
        native_detail::merge(tmp,generation,old,source);
        auto next=make_shared<Segment>(tmp);
        require(rename(tmp.c_str(),(dir+"/segment").c_str())==0);
        directory.sync();
        require(unlink(journal(generation).c_str())==0);
        lock_guard lock(state);
        outputBytes+=2*sizeof(native_detail::Header)+next->h.count*16;
        ++flushes;
        segment=std::move(next);
        frozen.reset();
        cv.notify_all();
    }
    void run(){
        try{
            if(bounded)return runBounded();
            while(true){
                unique_lock lock(state);
                cv.wait(lock,[&]{return stop || frozen;});
                if(!frozen)return;
                auto src=frozen;
                auto old=segment;
                auto generation=epoch-1;
                lock.unlock();
                publish(*src,old.get(),generation);
            }
        }catch(...){
            lock_guard lock(state);failure=current_exception();cv.notify_all();
        }
    }
    void rotate(){
        unique_lock lock(state);
        // Reserve a directory entry for replay if a crash leaves both journals.
        cv.wait(lock,[&]{return failure || (!frozen && (!bounded || runs->size()<32));});check();
        auto next=make_shared<Table>(capacity,grid);
        frozen=active;active=std::move(next);
        log.reset();logged=0;++epoch;
        cv.notify_all();
    }
public:
    int baseCount=0;
    // The budget covers the snapshot page cache, two tables and merge sort scratch.
    explicit Native(const string& pathName,int mib=8,Layout layout=Layout::Auto,Routing routing=Routing::Off):
        dir(openDirectory(pathName)),directory(dir,O_RDONLY){
        require(mib>=2 && mib<=128);
        require(flock(directory.fd,LOCK_EX|LOCK_NB)==0);
        int bytes=mib*1024*1024;
        capacity=1;
        while(2*capacity*(2*32+12)<=bytes*3/4)capacity*=2;
        viewCount=(bytes-76*capacity)/2/sizeof(View);
        views.reset(new View[viewCount]);
        int slots=(bytes-76*capacity-viewCount*sizeof(View))/(4*4096);
        for(int i=0;i<4;i++){
            base[i]=make_unique<Shard>(pathName,i,slots);
            require(base[i]->h.grid==base[0]->h.grid);
            baseCount+=base[i]->h.points;
        }
        grid.grid=base[0]->h.grid;
        tiered=layout!=Layout::Full;
        bounded=layout==Layout::Bounded;
        if(bounded && !fs::exists(dir+"/segment"))native_detail::install(dir,directory,{});
        if(fs::exists(dir+"/segment")){
            uint64_t magic;
            File(dir+"/segment",O_RDONLY).readAt(&magic,sizeof(magic),0);
            bounded=magic==native_detail::boundedMagic;
            tiered=bounded || magic==native_detail::manifestMagic;
            require(layout==Layout::Auto || layout==(bounded?Layout::Bounded:tiered?Layout::Tiered:Layout::Full));
            if(bounded){
                runs=make_shared<Runs>(native_detail::loadParts(dir));
                if(!runs->empty())epoch=runs->front()->h.epoch;
            }else if(tiered){
                runs=make_shared<Runs>(native_detail::restore(dir));
                epoch=runs->front()->h.epoch;
            }else{
                segment=make_shared<Segment>(dir+"/segment");
                epoch=segment->h.epoch;
            }
            fs::remove(journal(epoch));
        }
        routed=routing==Routing::Cells;
        if(routed && !bounded)throw invalid_argument("Cell routing requires the bounded layout");
        if(routed)for(auto& r:*runs)r->indexCells(grid);
        if(tiered && !runs)runs=make_shared<Runs>();
        // An interrupted publication can leave unreferenced, generated run files.
        for(auto& f:fs::directory_iterator(dir)){
            auto name=f.path().filename().string();
            if(bounded && (name=="compacting" || name=="flushing" || name=="installing" ||
                (name.starts_with("part-") && name.find_first_not_of("0123456789-",5)==string::npos))){
                if(none_of(runs->begin(),runs->end(),[&](auto& r){
                    return f.path()==native_detail::part(dir,r->h.epoch,r->level);
                }))fs::remove(f.path());
                continue;
            }
            if(!name.starts_with("run-") || name.size()==4 ||
                name.find_first_not_of("0123456789",4)!=string::npos)continue;
            if(!runs || none_of(runs->begin(),runs->end(),[&](auto& r){
                return name=="run-"+to_string(r->h.epoch);
            }))fs::remove(f.path());
        }
        for(;;){
            logged=0;
            ++epoch;
            active=make_shared<Table>(capacity,grid);
            if(!fs::exists(journal(epoch)))break;
            log=make_unique<File>(journal(epoch),O_RDWR|O_APPEND);
            replay(*log);
            if(!fs::exists(journal(epoch+1)))break;
            publish(*active,segment.get(),epoch);
            log.reset();
        }
        worker=thread([this]{run();});
    }
    ~Native(){
        {lock_guard lock(state);stop=true;cv.notify_all();}
        worker.join();
    }
    void apply(span<const Point> batch){
        if(batch.empty())return;
        require(batch.size()<=size_t(capacity));
        for(auto p:batch)require(p.id>=0 && (p.x==-1 || (p.x>=0 && p.x<Side && p.y>=0 && p.y<Side)));
        lock_guard write(writer);
        {lock_guard lock(state);check();}
        if(logged+batch.size()>size_t(capacity))rotate();
        try{
            if(!log){
                log=make_unique<File>(journal(epoch),O_RDWR|O_CREAT|O_EXCL|O_APPEND);
                directory.sync();
            }
            uint32_t n=batch.size();
            Record r{0x47544c01,n,~n,native_detail::checksum(batch)};
            log->writeAll(&r,sizeof(r));
            log->writeAll(batch.data(),batch.size_bytes());
            log->sync();
            logged+=n;
            unique_lock lock(active->gate);
            for(auto p:batch)active->put(p);
        }catch(...){
            lock_guard lock(state);poisoned=true;throw;
        }
    }
    // Flush publishes all earlier writes. Background merges may still be running.
    // Consolidate additionally waits for a single bounded run under the writer lock.
    void checkpoint(Checkpoint mode=Checkpoint::Flush){
        if(mode==Checkpoint::Consolidate && !bounded)
            throw invalid_argument("Consolidation requires the bounded layout");
        lock_guard write(writer);
        if(!active->rows.empty())rotate();
        unique_lock lock(state);
        if(mode==Checkpoint::Consolidate){draining=true;cv.notify_all();}
        cv.wait(lock,[&]{return failure || (!frozen && !draining);});check();
    }
    struct Metrics {uint64_t bytes,publications;size_t files;uint64_t interrupts,stored;};
    Metrics metrics(){
        lock_guard lock(state);
        // Count published bytes under the same lock as the run list. A directory
        // walk can race a rename or include a partially written compaction.
        uint64_t stored=0;
        if(runs && (bounded || !runs->empty())){
            stored=bounded?sizeof(native_detail::Directory):sizeof(native_detail::Manifest);
            for(auto& r:*runs)stored+=sizeof(native_detail::Header)+16*r->h.count;
        }else if(segment)stored=sizeof(native_detail::Header)+16*segment->h.count;
        return {outputBytes,flushes,runs?runs->size():size_t(bool(segment)),interruptions,stored};
    }
    template<class F> void eachOverride(F emit){
        checkpoint();
        lock_guard lock(state);
        if(runs){
            for(size_t i=0;i<runs->size();i++){
                Segment::Cursor<Point> stream(runs->at(i).get());
                while(stream.more()){
                    auto p=stream.get();++stream.pos;
                    if(!native_detail::shadowed(*runs,i,p.id))emit(p);
                }
            }
            return;
        }
        Segment::Cursor<Point> rows(segment.get());
        while(rows.more()){emit(rows.get());++rows.pos;}
    }
    void search(Top& t,Stats& stats){
        shared_ptr<Table> a,b;
        shared_ptr<Segment> disk;
        shared_ptr<const Runs> snapshot;
        {lock_guard lock(state);check();a=active;b=frozen;disk=segment;snapshot=runs;}
        shared_lock read(a->gate);
        bool dirty=!a->rows.empty() || bool(b);
        auto shadow=[&](int id){return dirty && (a->contains(id)||(b && b->contains(id)));};
        Segment::Cursor<Point> rows(disk.get());
        Segment::Cursor<int> ids(disk.get());
        for(auto region:split(0,0,Side,t.q)){
            if(region.lower>t.limit)break;
            ++stats.calls;
            auto& shard=*base[region.index];
            auto leaf=[&](int i){
                int key=region.index*grid.grid*grid.grid+i;
                a->each(key,[&](Point p){t.add(p);});
                if(b)b->each(key,[&](Point p){if(!a->contains(p.id))t.add(p);});
                // Cache only the immutable layers. Always recheck both newer tables.
                auto& view=views[(uint64_t(uint32_t(key)*2654435761u)*viewCount)>>32];
                unique_lock viewLock(view.lock);
                uint64_t generation=disk?disk->h.epoch:
                    snapshot && !snapshot->empty()?snapshot->front()->h.epoch:0;
                if(view.key==key && view.epoch==generation){
                    for(size_t k=0;k<view.size;k++)
                        if(!shadow(view.points[k].id))t.add(view.points[k]);
                    return;
                }
                bool fill=view.previous==key;
                view.previous=key;
                if(fill){view.key=-1;view.size=0;}
                else viewLock.unlock();
                auto offer=[&](Point p){
                    if(fill){
                        if(view.size==2048)fill=false;
                        else view.points[view.size++]=p;
                    }
                    if(!shadow(p.id))t.add(p);
                };
                if(snapshot)for(size_t r=0;r<snapshot->size();r++){
                    auto& run=*snapshot->at(r);
                    ++stats.candidates;
                    size_t low=0,high=run.h.count;
                    if(routed){
                        auto& block=run.route[key/32];
                        if(!(block.mask & (1u<<(key%32))))continue;
                        low=block.first;
                        high=run.route[key/32+1].first;
                    }
                    ++stats.visited;
                    Segment::Cursor<Point> stream(&run);
                    stream.seek([&](Point p){return grid.key(p)<key;},low,high);
                    while(stream.pos<high){
                        Point p=stream.get();
                        if(grid.key(p)!=key)break;
                        if(!native_detail::shadowed(*snapshot,r,p.id))offer(p);
                        ++stream.pos;
                    }
                }
                rows.seek([&](Point p){return grid.key(p)<key;});
                while(rows.more()){
                    Point p=rows.get();
                    if(grid.key(p)!=key)break;
                    offer(p);
                    ++rows.pos;
                }
                for(auto j=shard.offsets[i];j<shard.offsets[i+1];++j){
                    Page page;
                    {lock_guard lock(pages[region.index]);page=shard.load(j,stats);}
                    if(!page.count)continue;
                    ids.seek([&](int id){return id<page.rows[0].id;});
                    for(unsigned k=0;k<page.count;k++){
                        Point p=page.rows[k];
                        if(ids.more() && ids.get()==p.id){++ids.pos;continue;}
                        if(!snapshot || !native_detail::shadowed(*snapshot,snapshot->size(),p.id))offer(p);
                    }
                }
                if(fill){view.epoch=generation;view.key=key;}
            };
            shard.visitCells(region,t,leaf);
        }
    }
};
}
