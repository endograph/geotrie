#pragma once
#include "engine.h"
#include <sqlite3.h>
#include <span>
#include <cstring>
#include <map>
#include <queue>
#include <unordered_map>

namespace paged {
// One owner. SQLite holds every override. The direct-mapped RAM tree can be discarded.
class Mixed {
    friend class Background;
    unique_ptr<Shard> shards[4];
    sqlite3* db=nullptr;
    sqlite3_stmt *put=nullptr,*hidden=nullptr,*cold=nullptr;
    // The background engine uses a high-water mark to avoid looking up IDs
    // that cannot yet have a packed copy. Mixed uses its original SQL trigger.
    bool explicitMask=false;
    int maxPacked=-1;
    sqlite3_stmt *mask=nullptr,*forget=nullptr;
    sqlite3_stmt *readPack=nullptr,*readStale=nullptr;
    vector<unsigned> pressure;
    vector<bool> hasPack;
    queue<int> pending;
    unsigned threshold,quiet;
    uint64_t tick=0;
    unordered_map<int,uint64_t> due;
    // Packed pages contain overrides only. A row can be retired in a different
    // transaction from its replacement. Suppress old copies by (cell,id).
    template<class F> void packedRows(int key,F offer){
        if(key<0 || !hasPack[key])return;
        check(sqlite3_bind_int(readPack,1,key));
        check(sqlite3_bind_int(readStale,1,key));
        int rc=sqlite3_step(readStale);
        while(sqlite3_step(readPack)==SQLITE_ROW){
            auto data=static_cast<const unsigned char*>(sqlite3_column_blob(readPack,0));
            int bytes=sqlite3_column_bytes(readPack,0);
            require(bytes>0 && bytes%sizeof(Point)==0);
            for(int pos=0;pos<bytes;pos+=sizeof(Point)){
                Point p;
                memcpy(&p,data+pos,sizeof(p));
                if(rc==SQLITE_ROW && sqlite3_column_int(readStale,0)==p.id)
                    rc=sqlite3_step(readStale);
                else offer(p);
            }
        }
        require(rc==SQLITE_DONE);
        check(sqlite3_reset(readStale));check(sqlite3_reset(readPack));
    }
    void runKey(const char* sql,int key){
        auto st=prepare(sql);
        check(sqlite3_bind_int(st,1,key));
        int rc=sqlite3_step(st);
        check(sqlite3_finalize(st));require(rc==SQLITE_DONE);
    }
    void compact(int key){
        // Merge only this cell. Indexable shadow IDs remain for the immutable base.
        map<int,Point> rows;
        packedRows(key,[&](Point p){rows.emplace(p.id,p);});
        check(sqlite3_bind_int(cold,1,key));
        long count=0;
        while(sqlite3_step(cold)==SQLITE_ROW){
            int id=sqlite3_column_int(cold,0);
            maxPacked=max(maxPacked,id);
            if(key>=0)rows[id]={sqlite3_column_int(cold,1),sqlite3_column_int(cold,2),id};
            ++count;
        }
        check(sqlite3_reset(cold));
        runKey("DELETE FROM pages WHERE cell=?",key);
        runKey("DELETE FROM stale WHERE cell=?",key);
        runKey("INSERT INTO loc SELECT id,cell FROM delta WHERE cell=?",key);
        runKey("DELETE FROM delta WHERE cell=?",key);
        auto st=prepare("INSERT INTO pages VALUES(?,?,?)");
        auto it=rows.begin();
        int page=0;
        while(it!=rows.end()){
            Point buf[320];
            int n=0;
            while(n<320 && it!=rows.end()){buf[n++]=it->second;++it;}
            check(sqlite3_bind_int(st,1,key));
            check(sqlite3_bind_int(st,2,page++));
            check(sqlite3_bind_blob(st,3,buf,n*sizeof(Point),SQLITE_TRANSIENT));
            require(sqlite3_step(st)==SQLITE_DONE);
            check(sqlite3_reset(st));
        }
        check(sqlite3_finalize(st));
        if(key>=0)hasPack[key]=!rows.empty();
        retired+=count;rewritten+=rows.size();++merges;
    }
    BasicTree<true,16,0,true> recent;
    vector<int> ids;
    vector<bool> spilled;
    int grid,w;
    bool valid=true,changed=false;
    int slot(int id) const {return id%ids.size();}
    int cell(Point p) const {
        if(p.x<0)return -1;
        int region=(p.x>=Side/2)+2*(p.y>=Side/2);
        return region*grid*grid+(p.y/w%grid)*grid+p.x/w%grid;
    }
    void check(int rc){
        if(rc!=SQLITE_OK)throw runtime_error(sqlite3_errmsg(db));
    }
    void exec(const char* sql){check(sqlite3_exec(db,sql,nullptr,nullptr,nullptr));}
    sqlite3_stmt* prepare(const char* sql){
        sqlite3_stmt* st=nullptr;
        check(sqlite3_prepare_v2(db,sql,-1,&st,nullptr));
        return st;
    }
    void enablePacking(){
        if(readPack)return;
        {
            exec("BEGIN IMMEDIATE;"
                 "CREATE TABLE IF NOT EXISTS pages(cell INTEGER,seq INTEGER,data BLOB,PRIMARY KEY(cell,seq)) WITHOUT ROWID;"
                 "CREATE TABLE IF NOT EXISTS loc(id INTEGER PRIMARY KEY,cell INTEGER);"
                 "CREATE TABLE IF NOT EXISTS stale(cell INTEGER,id INTEGER,PRIMARY KEY(cell,id)) WITHOUT ROWID;"
                 "CREATE TRIGGER IF NOT EXISTS supersede AFTER INSERT ON delta BEGIN "
                 "INSERT INTO stale SELECT cell,id FROM loc WHERE id=new.id AND cell>=0;"
                 "DELETE FROM loc WHERE id=new.id; END;COMMIT;");
            if(explicitMask){
                exec("DROP TRIGGER supersede");
                auto high=prepare("SELECT coalesce(max(id),-1) FROM loc");
                require(sqlite3_step(high)==SQLITE_ROW);
                maxPacked=sqlite3_column_int(high,0);
                check(sqlite3_finalize(high));
                mask=prepare("INSERT INTO stale SELECT cell,id FROM loc WHERE id=? AND cell>=0");
                forget=prepare("DELETE FROM loc WHERE id=?");
            }
            readPack=prepare("SELECT data FROM pages WHERE cell=? ORDER BY seq");
            readStale=prepare("SELECT id FROM stale WHERE cell=? ORDER BY id");
            auto st=prepare("SELECT cell FROM pages WHERE seq=0");
            while(sqlite3_step(st)==SQLITE_ROW)hasPack.at(sqlite3_column_int(st,0))=true;
            check(sqlite3_finalize(st));
        }
        sqlite3_finalize(hidden);
        hidden=prepare("SELECT id FROM delta WHERE id BETWEEN ?1 AND ?2 UNION ALL "
                       "SELECT id FROM loc WHERE id BETWEEN ?1 AND ?2 ORDER BY id");
    }
    // Admit a cell on its second visit. Never retain more than 2048 rows per entry.
    struct View {int key=-1,previous=-1;vector<Point> rows;};
    vector<View> views;
    unordered_map<int,int> owner;
    int viewSlot(int key)const{return (uint64_t(uint32_t(key)*2654435761u)*views.size())>>32;}
    void clearView(int i){
        auto& v=views[i];
        for(auto p:v.rows)owner.erase(p.id);
        v.rows.clear();
        v.key=-1;
    }
    void invalidate(Point p){
        if(views.empty())return;
        auto it=owner.find(p.id);
        if(it!=owner.end())clearView(it->second);
        if(p.x>=0){
            int key=cell(p),i=viewSlot(key);
            if(views[i].key==key)clearView(i);
        }
    }
    void publish(Point p){
        int k=slot(p.id);
        if(p.x<0){
            if(ids[k]==p.id){recent.remove(k);ids[k]=-1;}
            return;
        }
        if(ids[k]>=0 && ids[k]!=p.id){
            spilled[cell(positions[k])]=true;
            evictions++;
        }
        ids[k]=p.id;
        positions[k]=p;
        recent.put({p.x,p.y,k});
    }
    vector<Point> positions;
    struct Ranked {
        Top& out;
        const vector<int>& ids;
        Point q;
        int64_t& limit;
        void add(Point p){p.id=ids[p.id];out.add(p);}
    };
    void leaf(Shard& shard,int region,int i,Top& t,Stats& s){
        int key=region*grid*grid+i;
        View* fill=nullptr;
        int index=0;
        if(!views.empty()){
            index=viewSlot(key);
            auto& v=views[index];
            if(v.key==key){
                ++viewHits;
                for(auto p:v.rows)if(ids[slot(p.id)]!=p.id)t.add(p);
                return;
            }
            // Delay replacement until a second visit to avoid pollution by one-off reads.
            if(v.previous==key){
                clearView(index);
                fill=&v;
            }
            v.previous=key;
        }
        auto offer=[&](Point p){
            if(fill){
                if(fill->rows.size()==2048){fill->rows.clear();fill=nullptr;}
                else fill->rows.push_back(p);
            }
            if(ids[slot(p.id)]!=p.id)t.add(p);
        };
        packedRows(key,offer);
        // A false positive in this bitset costs a lookup. Never clear it during a run.
        if(fill || spilled[key]){
            check(sqlite3_bind_int(cold,1,key));
            while(sqlite3_step(cold)==SQLITE_ROW){
                int id=sqlite3_column_int(cold,0);
                offer({sqlite3_column_int(cold,1),sqlite3_column_int(cold,2),id});
            }
            check(sqlite3_reset(cold));
        }
        for(auto j=shard.offsets[i];j<shard.offsets[i+1];j++){
            auto& page=shard.load(j,s);
            if(!page.count)continue;
            // Builder emits increasing, contiguous IDs. One ordered range per page.
            unsigned k=0;
            if(changed){
                check(sqlite3_bind_int(hidden,1,page.rows[0].id));
                check(sqlite3_bind_int(hidden,2,page.rows[page.count-1].id));
                while(sqlite3_step(hidden)==SQLITE_ROW){
                    int id=sqlite3_column_int(hidden,0);
                    while(k<page.count && page.rows[k].id<id)offer(page.rows[k++]);
                    require(k<page.count && page.rows[k].id==id);
                    ++k;
                }
                check(sqlite3_reset(hidden));
            }
            while(k<page.count)offer(page.rows[k++]);
        }
        if(fill){
            fill->key=key;
            for(auto p:fill->rows)owner.emplace(p.id,index);
        }
    }
public:
    long retired=0,rewritten=0,merges=0;
    long evictions=0,viewHits=0;
    int baseCount=0;
    Mixed(const string& dir,int slots=32768,int pages=64,int cells=64,unsigned trigger=0,unsigned delay=0,bool reclaim=false):
        threshold(trigger),quiet(delay),recent(slots),ids(slots,-1),views(cells),positions(slots){
        require(slots>0);
        if(access((dir+"/native").c_str(),F_OK)==0)
            throw runtime_error("native data present: use the offline copy tool");
        for(int i=0;i<4;i++){
            shards[i]=make_unique<Shard>(dir,i,pages);
            require(shards[i]->h.grid==shards[0]->h.grid);
            baseCount+=shards[i]->h.points;
        }
        grid=shards[0]->h.grid;w=shards[0]->w;
        check(sqlite3_open((dir+"/changes.db").c_str(),&db));
        explicitMask=reclaim;
        if(reclaim)exec("PRAGMA auto_vacuum=INCREMENTAL");
        exec("PRAGMA journal_mode=WAL;PRAGMA synchronous=FULL;PRAGMA cache_size=-2048;"
             "PRAGMA mmap_size=0;PRAGMA wal_autocheckpoint=512;"
             "CREATE TABLE IF NOT EXISTS delta(id INTEGER PRIMARY KEY,cell INTEGER,x INTEGER,y INTEGER);"
             "CREATE INDEX IF NOT EXISTS bycell ON delta(cell,id,x,y);");
        int cellsTotal=4*grid*grid;
        hasPack.assign(cellsTotal,false);
        if(threshold)pressure.assign(cellsTotal+1,0);
        auto exists=prepare("SELECT count(*) FROM sqlite_master WHERE type='table' AND name='pages'");
        require(sqlite3_step(exists)==SQLITE_ROW);
        bool enabled=threshold || sqlite3_column_int(exists,0);
        check(sqlite3_finalize(exists));
        if(enabled)enablePacking();
        else hidden=prepare("SELECT id FROM delta WHERE id BETWEEN ? AND ? ORDER BY id");
        put=prepare("INSERT INTO delta VALUES(?,?,?,?) ON CONFLICT(id) DO UPDATE SET cell=excluded.cell,x=excluded.x,y=excluded.y");
        cold=prepare("SELECT id,x,y FROM delta WHERE cell=?");
        auto any=prepare(enabled?"SELECT EXISTS(SELECT 1 FROM delta) OR EXISTS(SELECT 1 FROM loc)":
                                 "SELECT EXISTS(SELECT 1 FROM delta)");
        require(sqlite3_step(any)==SQLITE_ROW);
        changed=sqlite3_column_int(any,0);
        check(sqlite3_finalize(any));
        spilled.assign(cellsTotal,changed);
    }
    Mixed(const Mixed&)=delete;
    ~Mixed(){
        sqlite3_finalize(put);sqlite3_finalize(hidden);sqlite3_finalize(cold);
        sqlite3_finalize(mask);sqlite3_finalize(forget);
        sqlite3_finalize(readPack);sqlite3_finalize(readStale);
        sqlite3_close(db);
    }
    void apply(span<const Point> batch){
        require(valid);
        for(auto p:batch)require(p.id>=0 && (p.x==-1 || (p.x>=0 && p.x<Side && p.y>=0 && p.y<Side)));
        valid=false; // On failure discard this instance and reopen from SQLite.
        exec("BEGIN IMMEDIATE");
        for(auto p:batch){
            if(explicitMask && p.id<=maxPacked){
                for(auto st:{mask,forget}){
                    check(sqlite3_bind_int(st,1,p.id));
                    require(sqlite3_step(st)==SQLITE_DONE);
                    check(sqlite3_reset(st));
                }
            }
            check(sqlite3_bind_int(put,1,p.id));
            check(sqlite3_bind_int(put,2,cell(p)));
            check(sqlite3_bind_int(put,3,p.x));
            check(sqlite3_bind_int(put,4,p.y));
            if(sqlite3_step(put)!=SQLITE_DONE)throw runtime_error(sqlite3_errmsg(db));
            check(sqlite3_reset(put));
        }
        if(threshold){
            ++tick;
            for(auto p:batch){
                int key=cell(p);
                auto& writes=pressure[key+1];
                if(writes<threshold && ++writes==threshold)pending.push(key);
                if(quiet && writes==threshold)due[key]=tick+quiet;
            }
            // Revisit one candidate per commit. Active cells yield to quieter ones.
            if(!pending.empty()){
                int key=pending.front();pending.pop();
                if(quiet && tick<due.at(key))pending.push(key);
                else {
                    compact(key);
                    pressure[key+1]=0;
                    due.erase(key);
                }
            }
        }
        exec("COMMIT");
        for(auto p:batch){invalidate(p);publish(p);}
        valid=changed=true;
    }
    void search(Top& t,Stats& s){
        require(valid);
        Ranked r{t,ids,t.q,t.limit};
        recent.search(r);
        for(auto c:split(0,0,Side,t.q)){
            if(c.lower>t.limit)break;
            ++s.calls;
            auto& shard=*shards[c.index];
            auto f=[&](int i){leaf(shard,c.index,i,t,s);};
            shard.visitCells(c,t,f);
        }
    }
    array<long,3> counts(){
        array<long,3> result{};
        auto st=prepare(readPack?"SELECT count(*),(SELECT count(*) FROM loc),(SELECT count(*) FROM stale) FROM delta":
                                 "SELECT count(*),0,0 FROM delta");
        require(sqlite3_step(st)==SQLITE_ROW);
        for(int i=0;i<3;i++)result[i]=sqlite3_column_int64(st,i);
        check(sqlite3_finalize(st));return result;
    }
    // Export the current logical overrides, including retired deletes. Single owner.
    template<class F> void eachOverride(F emit){
        require(valid);
        auto st=prepare(readPack?
            "SELECT id,x,y FROM delta UNION ALL SELECT id,-1,0 FROM loc WHERE cell=-1":
            "SELECT id,x,y FROM delta");
        try {
            while(sqlite3_step(st)==SQLITE_ROW)
                emit(Point{sqlite3_column_int(st,1),sqlite3_column_int(st,2),sqlite3_column_int(st,0)});
        }catch(...){sqlite3_finalize(st);throw;}
        check(sqlite3_finalize(st));
        for(int key=0;key<int(hasPack.size());key++)if(hasPack[key])packedRows(key,emit);
    }
    void checkpoint(){exec("PRAGMA wal_checkpoint(TRUNCATE)");}
};
}
