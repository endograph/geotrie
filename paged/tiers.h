#pragma once
#include <sys/mman.h>
#include <queue>
#include <functional>

// Included from native.h after the original segment format and writer.
namespace paged::native_detail {
struct Run : Segment {
    void* mapping=MAP_FAILED;
    size_t length=0;
    const int* ids=nullptr;
    // Blocked Bloom filter. False positives fall through to an exact search.
    vector<uint64_t> filter;
    static uint32_t mix(uint32_t x){
        x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;
        return x^(x>>16);
    }
    static uint64_t bits(uint32_t h){
        return (1ULL<<(h&63)) | (1ULL<<((h>>6)&63)) | (1ULL<<((h>>12)&63));
    }
    // Bounded layout keeps only low words, indexed by the high 16 bits.
    vector<uint16_t> lows;
    vector<uint32_t> starts;
    // One immutable column of the routing index per run. The Runs snapshot
    // shares unchanged columns across publications and pins them for readers.
    struct Block {uint32_t mask=0,first=0;};
    vector<Block> route;
    void indexCells(Grid grid,const function<void()>& pause={}){
        size_t blocks=4*grid.grid*grid.grid/32;
        route.resize(blocks+1);
        size_t next=0;
        Point batch[4096];
        for(size_t pos=0;pos<h.count;){
            if(pause)pause();
            size_t n=min<size_t>(size(batch),h.count-pos);
            file.readAt(batch,n*sizeof(Point),offset<Point>(pos));
            for(size_t i=0;i<n;i++){
                int key=grid.key(batch[i]);
                if(key<0)continue; // Tombstones still participate in ID shadowing.
                size_t block=key/32;
                while(next<=block)route[next++].first=pos+i;
                route[block].mask|=1u<<(key%32);
            }
            pos+=n;
        }
        while(next<=blocks)route[next++].first=h.count;
    }
    unsigned level;
    Run(const string& path,unsigned level,bool compact=false,const function<void()>& pause={}):Segment(path),level(level){
        if(!h.count)return;
        size_t words=1;
        while(words<131072 && words*8<h.count)words*=2;
        filter.resize(words);
        if(compact){
            Cursor<int> stream(this);
            lows.reserve(h.count);
            int prev=-1;
            while(stream.more()){
                if(pause && stream.pos%4096==0)pause();
                int id=stream.get();
                require(id>prev);
                prev=id;
                while(starts.size()<=unsigned(id>>16))starts.push_back(stream.pos);
                lows.push_back(uint16_t(id));
                auto x=mix(id);
                filter[(mix(x)>>15)&(words-1)]|=bits(x);
                ++stream.pos;
            }
            starts.push_back(h.count);
            return;
        }
        size_t offset=Segment::offset<int>(0);
        size_t extra=offset%size_t(sysconf(_SC_PAGESIZE));
        length=extra+4*h.count;
        mapping=mmap(nullptr,length,PROT_READ,MAP_PRIVATE,file.fd,offset-extra);
        require(mapping!=MAP_FAILED);
        ids=reinterpret_cast<const int*>(static_cast<char*>(mapping)+extra);
        for(uint64_t i=0;i<h.count;i++){
            auto x=mix(ids[i]);
            filter[(mix(x)>>15)&(words-1)]|=bits(x);
        }
    }
    ~Run(){if(mapping!=MAP_FAILED)munmap(mapping,length);}
    bool contains(int id)const{
        if(!h.count || id<0 || (ids && (id<ids[0] || id>ids[h.count-1])))return false;
        auto x=mix(id);
        auto mask=bits(x);
        if((filter[(mix(x)>>15)&(filter.size()-1)]&mask)!=mask)return false;
        if(ids)return binary_search(ids,ids+h.count,id);
        size_t hi=id>>16;
        return hi+1<starts.size() && binary_search(lows.begin()+starts[hi],
                                                  lows.begin()+starts[hi+1],uint16_t(id));
    }
};
using Runs=vector<shared_ptr<Run>>; // newest first
inline bool shadowed(const Runs& runs,size_t before,int id){
    for(size_t i=0;i<before;i++)if(runs[i]->contains(id))return true;
    return false;
}
constexpr uint64_t manifestMagic=0x47544e5449455201ULL;
struct Manifest {
    uint64_t magic=manifestMagic,epoch=0;
    uint64_t levels[64]{};
};
inline string runPath(const string& dir,uint64_t gen){return dir+"/run-"+to_string(gen);}
inline Runs restore(const string& dir){
    File file(dir+"/segment",O_RDONLY);
    Manifest m;
    file.readAt(&m,sizeof(m),0);
    require(m.magic==manifestMagic);
    Runs runs;
    for(unsigned i=0;i<64;i++){
        uint64_t gen=m.levels[i];
        if(!gen)continue;
        require(runs.empty()?gen==m.epoch:gen<runs.back()->h.epoch);
        auto r=make_shared<Run>(runPath(dir,gen),i);
        require(r->h.epoch==gen);
        runs.push_back(r);
    }
    require(!runs.empty());
    return runs;
}

// Fold all consecutive occupied levels into one output without intermediate files.
inline void fold(const string& tmp,uint64_t gen,const Runs& runs,size_t n,const Table& source,const function<void()>& pause={}){
    if(!n){merge(tmp,gen,nullptr,source);return;}
    File out(tmp,O_CREAT|O_TRUNC|O_WRONLY);
    Header h{version,gen,0};
    out.writeAll(&h,sizeof(h));
    vector<Point> v;
    v.reserve(source.rows.size());
    for(auto& e:source.rows)v.push_back(e.p);
    auto order=[&](Point p){return source.grid.order(p);};
    sort(v.begin(),v.end(),[&](Point a,Point b){return order(a)<order(b);});
    vector<Segment::Cursor<Point>> streams;
    streams.reserve(n);
    for(size_t i=0;i<n;i++)streams.emplace_back(runs[i].get());
    struct Item {Point p;size_t i;};
    auto later=[&](Item a,Item b){return order(a.p)>order(b.p);};
    priority_queue<Item,vector<Item>,decltype(later)> heap(later);
    size_t work=0;
    auto tick=[&]{if(pause && ++work%4096==0)pause();};
    auto push=[&](size_t i){
        auto& s=streams[i];
        while(s.more()){
            tick();
            auto p=s.get();++s.pos;
            if(source.contains(p.id)||shadowed(runs,i,p.id))continue;
            heap.push({p,i});break;
        }
    };
    for(size_t i=0;i<n;i++)push(i);
    Buffer<Point> rows(out);
    auto it=v.begin();
    while(!heap.empty()){
        auto [p,i]=heap.top();heap.pop();
        while(it!=v.end() && order(*it)<order(p))rows.add(*it++);
        rows.add(p);++h.count;
        push(i);
    }
    while(it!=v.end())rows.add(*it++);
    rows.flush();
    h.count+=v.size();

    sort(v.begin(),v.end(),[](Point a,Point b){return a.id<b.id;});
    using Id=pair<int,size_t>;
    priority_queue<Id,vector<Id>,greater<Id>> ids;
    vector<Segment::Cursor<int>> keys;
    keys.reserve(n);
    for(size_t i=0;i<n;i++)keys.emplace_back(runs[i].get());
    vector<size_t> pos(n+1);
    auto advance=[&](size_t i){
        size_t k=pos[i]++;
        if(i==n){if(k<v.size())ids.emplace(v[k].id,i);}
        else if(k<runs[i]->h.count){
            keys[i].pos=k;
            ids.emplace(runs[i]->ids?runs[i]->ids[k]:keys[i].get(),i);
        }
    };
    for(size_t i=0;i<=n;i++)advance(i);
    Buffer<int> sorted(out);
    int last=-1;
    uint64_t count=0;
    while(!ids.empty()){
        tick();
        auto [id,i]=ids.top();ids.pop();advance(i);
        if(last==id)continue;
        sorted.add(id);last=id;++count;
    }
    require(count==h.count);
    sorted.flush();
    require(lseek(out.fd,0,SEEK_SET)==0);
    out.writeAll(&h,sizeof(h));out.sync();
}
}
