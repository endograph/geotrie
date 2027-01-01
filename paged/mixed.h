#pragma once
#include "engine.h"
#include <sqlite3.h>
#include <span>
#include <unordered_map>

namespace paged {
// One owner. SQLite holds every override. The direct-mapped RAM tree can be discarded.
class Mixed {
    unique_ptr<Shard> shards[4];
    sqlite3* db=nullptr;
    sqlite3_stmt *put=nullptr,*hidden=nullptr,*cold=nullptr;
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
    long evictions=0,viewHits=0;
    int baseCount=0;
    Mixed(const string& dir,int slots=32768,int pages=64,int cells=64):
        recent(slots),ids(slots,-1),views(cells),positions(slots){
        require(slots>0);
        for(int i=0;i<4;i++){
            shards[i]=make_unique<Shard>(dir,i,pages);
            require(shards[i]->h.grid==shards[0]->h.grid);
            baseCount+=shards[i]->h.points;
        }
        grid=shards[0]->h.grid;w=shards[0]->w;
        check(sqlite3_open((dir+"/changes.db").c_str(),&db));
        exec("PRAGMA journal_mode=WAL;PRAGMA synchronous=FULL;PRAGMA cache_size=-2048;"
             "PRAGMA mmap_size=0;PRAGMA wal_autocheckpoint=512;"
             "CREATE TABLE IF NOT EXISTS delta(id INTEGER PRIMARY KEY,cell INTEGER,x INTEGER,y INTEGER);"
             "CREATE INDEX IF NOT EXISTS bycell ON delta(cell,id,x,y);");
        put=prepare("INSERT INTO delta VALUES(?,?,?,?) ON CONFLICT(id) DO UPDATE SET cell=excluded.cell,x=excluded.x,y=excluded.y");
        cold=prepare("SELECT id,x,y FROM delta WHERE cell=?");
        hidden=prepare("SELECT id FROM delta WHERE id BETWEEN ? AND ? ORDER BY id");
        auto any=prepare("SELECT EXISTS(SELECT 1 FROM delta)");
        require(sqlite3_step(any)==SQLITE_ROW);
        changed=sqlite3_column_int(any,0);
        check(sqlite3_finalize(any));
        // Reopening requires no replay. Treat all cells as potentially spilled.
        spilled.assign(4*grid*grid,changed);
    }
    Mixed(const Mixed&)=delete;
    ~Mixed(){
        sqlite3_finalize(put);sqlite3_finalize(hidden);sqlite3_finalize(cold);
        sqlite3_close(db);
    }
    void apply(span<const Point> batch){
        require(valid);
        for(auto p:batch)require(p.id>=0 && (p.x==-1 || (p.x>=0 && p.x<Side && p.y>=0 && p.y<Side)));
        valid=false; // On failure discard this instance and reopen from SQLite.
        exec("BEGIN IMMEDIATE");
        for(auto p:batch){
            check(sqlite3_bind_int(put,1,p.id));
            check(sqlite3_bind_int(put,2,cell(p)));
            check(sqlite3_bind_int(put,3,p.x));
            check(sqlite3_bind_int(put,4,p.y));
            if(sqlite3_step(put)!=SQLITE_DONE)throw runtime_error(sqlite3_errmsg(db));
            check(sqlite3_reset(put));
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
    void checkpoint(){exec("PRAGMA wal_checkpoint(TRUNCATE)");}
};
}
