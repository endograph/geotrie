#pragma once
#include "mixed.h"
#include <atomic>
#include <climits>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <set>

namespace paged {
// All database operations share one gate. A cell rewrite is atomic relative
// to both view lookups and writes. Sleep and queue admission never hold the
// database open in a transaction.
class Background {
    using Clock=chrono::steady_clock;
    Mixed engine;
    mutex gate;
    condition_variable cv;
    atomic<unsigned> foreground{0};
    vector<unsigned> writes;
    // One deadline per nominated cell. A later arrival moves its deadline.
    set<pair<uint64_t,int>> deadlines;
    unordered_map<int,uint64_t> nominated;
    uint64_t tick=0;
    unsigned trigger,quiet,duty;
    Clock::time_point last=Clock::now();
    chrono::microseconds idle;
    bool stopping=false;
    unsigned drainers=0;
    exception_ptr failure;
    thread worker;

    bool ready() const {return !deadlines.empty() && deadlines.begin()->first<=tick;}
    void verify(){
        if(failure)rethrow_exception(failure);
        require(engine.valid);
    }
    void nominate(span<const Point> batch){
        ++tick;
        for(auto p:batch){
            int key=engine.cell(p);
            unsigned& n=writes[key+1];
            if(n<trigger && ++n<trigger)continue;
            auto& old=nominated[key];
            if(old==tick+quiet)continue;
            deadlines.erase({old,key});
            old=tick+quiet;
            deadlines.emplace(old,key);
        }
    }
    void run(){
        unique_lock lock(gate);
        auto next=Clock::now();
        try {
            while(!stopping){
                if(!ready() || foreground || !engine.valid){cv.wait(lock);continue;}
                auto now=Clock::now();
                // Budget applies while busy. Once idle, finish eligible work.
                auto allowed=duty?min(next,last+idle):last+idle;
                if(now<allowed){cv.wait_until(lock,allowed);continue;}
                engine.enablePacking();
                engine.exec("BEGIN IMMEDIATE");
                int budget=now>=last+idle?8:1;
                do {
                    int key=deadlines.begin()->second;
                    engine.compact(key);
                    writes[key+1]=0;
                    deadlines.erase(deadlines.begin());
                    nominated.erase(key);
                }while(--budget && !foreground && ready());
                if(!ready())engine.exec("PRAGMA incremental_vacuum");
                engine.exec("COMMIT");
                auto end=Clock::now();
                if(duty)next=end+(end-now)*(100-duty)/duty;
                cv.notify_all();
                lock.unlock();
                this_thread::yield();
                lock.lock();
            }
        }catch(...){
            failure=current_exception();
            sqlite3_exec(engine.db,"ROLLBACK",nullptr,nullptr,nullptr);
            cv.notify_all();
        }
    }
    struct Request {
        Background& bg;
        unique_lock<mutex> lock;
        explicit Request(Background& b):bg(b),lock(b.gate,defer_lock){
            ++bg.foreground;
            lock.lock();
            --bg.foreground;
            bg.verify();
        }
        ~Request(){bg.last=Clock::now();if(bg.drainers || bg.ready() || !bg.engine.valid)bg.cv.notify_all();}
    };
public:
    struct Status {long merges,retired;size_t queued,eligible;};
    Background(const string& path,unsigned threshold,unsigned delay,unsigned percent=3,
               unsigned idleUs=2000,int slots=32768,int pages=64,int cells=64):
        engine(path,slots,pages,cells,0,0,true),trigger(threshold),quiet(delay),duty(percent),idle(idleUs){
        require(trigger && duty<=100);
        writes.resize(4*engine.grid*engine.grid+1);
        worker=thread([this]{run();});
    }
    ~Background(){
        {lock_guard lock(gate);stopping=true;cv.notify_all();}
        worker.join();
    }
    void apply(span<const Point> batch){
        Request request(*this);
        engine.apply(batch);
        nominate(batch);
    }
    void search(Top& t,Stats& s){Request request(*this);engine.search(t,s);}
    Status status(){
        lock_guard lock(gate);
        verify();
        auto it=deadlines.upper_bound({tick,INT_MAX});
        return {engine.merges,engine.retired,deadlines.size(),size_t(distance(deadlines.begin(),it))};
    }
    void drain(){
        unique_lock lock(gate);
        ++drainers;
        cv.wait(lock,[&]{return failure || !engine.valid || !ready();});
        --drainers;
        verify();
    }
    void checkpoint(){Request request(*this);engine.checkpoint();}
    array<long,3> counts(){Request request(*this);return engine.counts();}
    int points() const {return engine.baseCount;}
};
}
