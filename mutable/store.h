#pragma once
#include "tree.h"
#include <sqlite3.h>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <random>
#include <stdexcept>
#include <string>
using namespace moving;
using namespace std;
using Clock=chrono::steady_clock;
using Samples=vector<double>;
double us(Clock::time_point t){return chrono::duration<double,micro>(Clock::now()-t).count();}
enum Kind {Plain, Hybrid, Rtree};
struct Store {
    sqlite3* db=nullptr;
    sqlite3_stmt *write=nullptr,*del=nullptr,*find=nullptr,*knn=nullptr;
    static int distanceOrder(sqlite3_rtree_query_info* q) {
        auto* a=q->aCoord;
        auto* p=q->aParam;
        double x=p[0]-clamp(p[0],a[0],a[1]),y=p[1]-clamp(p[1],a[2],a[3]);
        q->rScore=x*x+y*y;
        q->eWithin=q->rScore<=p[2]?PARTLY_WITHIN:NOT_WITHIN;
        return SQLITE_OK;
    }
    Kind k;
    unique_ptr<Tree> tree;
    void check(int rc) {
        if(rc!=SQLITE_OK) throw runtime_error(sqlite3_errmsg(db));
    }
    void exec(const char* s){check(sqlite3_exec(db,s,nullptr,nullptr,nullptr));}
    sqlite3_stmt* prepare(const char* s) {
        sqlite3_stmt* stmt=nullptr;
        check(sqlite3_prepare_v2(db,s,-1,&stmt,nullptr)); return stmt;
    }
    template<class F> void rows(sqlite3_stmt* stmt,F f) {
        while(sqlite3_step(stmt)==SQLITE_ROW)
            f(Point{sqlite3_column_int(stmt,1),sqlite3_column_int(stmt,2),sqlite3_column_int(stmt,0)});
        check(sqlite3_reset(stmt));
    }
    Store(const string& path,Kind kind,int cap,bool fresh,int kib=16384):k(kind) {
        check(sqlite3_open(path.c_str(),&db));
        exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; PRAGMA wal_autocheckpoint=1000;");
        exec(("PRAGMA cache_size=-"+to_string(kib)).c_str());
        if(fresh) exec(k==Rtree?"CREATE VIRTUAL TABLE p USING rtree_i32(id,x,x2,y,y2)":
                               "CREATE TABLE p(id INTEGER PRIMARY KEY,x INTEGER,y INTEGER)");
        write=prepare(k==Rtree?"INSERT OR REPLACE INTO p VALUES(?1,?2,?2,?3,?3)":
                              "INSERT INTO p VALUES(?1,?2,?3) ON CONFLICT(id) DO UPDATE SET x=excluded.x,y=excluded.y");
        del=prepare("DELETE FROM p WHERE id=?");
        find=prepare(k==Rtree?"SELECT id,x,y FROM p WHERE x>=?1 AND x2<=?2 AND y>=?3 AND y2<=?4":
                             "SELECT id,x,y FROM p WHERE x BETWEEN ?1 AND ?2 AND y BETWEEN ?3 AND ?4");
        if(k==Rtree) {
            check(sqlite3_rtree_query_callback(db,"nearby",distanceOrder,nullptr,nullptr));
            knn=prepare("SELECT id,x,y FROM p WHERE id MATCH nearby(?1,?2,?3)");
        }
        if(k==Hybrid) {
            tree=make_unique<Tree>(cap);
            if(!fresh) {
                auto s=prepare("SELECT id,x,y FROM p");
                rows(s,[&](Point p){tree->put(p);});
                sqlite3_finalize(s);
            }
        }
    }
    ~Store(){
        sqlite3_finalize(write); sqlite3_finalize(del); sqlite3_finalize(find); sqlite3_finalize(knn);
        sqlite3_close(db);
    }
    void apply(Point p) {
        auto stmt=p.x<0?del:write;
        check(sqlite3_bind_int(stmt,1,p.id));
        if(p.x>=0) {
            check(sqlite3_bind_int(stmt,2,p.x)); check(sqlite3_bind_int(stmt,3,p.y));
        }
        if(sqlite3_step(stmt)!=SQLITE_DONE) throw runtime_error(sqlite3_errmsg(db));
        check(sqlite3_reset(stmt));
        if(tree) {if(p.x<0) tree->remove(p.id); else tree->put(p);}
    }
    Top query(Point p,int r,bool ordered=false) {
        Top t(p,r);
        if(tree) tree->search(t);
        else if(ordered && knn) {
            check(sqlite3_bind_int(knn,1,p.x));
            check(sqlite3_bind_int(knn,2,p.y));
            check(sqlite3_bind_int64(knn,3,t.limit));
            while(sqlite3_step(knn)==SQLITE_ROW) {
                Point v{sqlite3_column_int(knn,1),sqlite3_column_int(knn,2),sqlite3_column_int(knn,0)};
                if(square(v.x-p.x)+square(v.y-p.y)>t.limit) break;
                t.add(v);
            }
            check(sqlite3_reset(knn));
        }
        else {
            int j=0;
            for(int a:{p.x-r,p.x+r,p.y-r,p.y+r}) check(sqlite3_bind_int(find,++j,a));
            rows(find,[&](Point v){t.add(v);});
        }
        return t;
    }
};
double pct(Samples& s,double f) {
    sort(s.begin(),s.end());return s.at(size_t(ceil(f*s.size()))-1);
}
