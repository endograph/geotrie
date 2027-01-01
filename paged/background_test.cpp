#include "background.h"
#include <sys/wait.h>
using namespace paged;
int main(int argc,char** argv){
    require(argc==2);
    string dir=argv[1];
    build(dir,4);
    vector<Point> truth;
    for(int i=0;i<4;i++){
        Shard shard(dir,i,1);
        Stats s;
        for(unsigned j=0;j<shard.h.pages;j++){
            auto& page=shard.load(j,s);
            for(unsigned k=0;k<page.count;k++)truth.push_back(page.rows[k]);
        }
    }
    int n=truth.size(),checks=0;
    truth.resize(n+80,{-1,0,0});
    auto check=[&](auto& db,Point q,int radius){
        Top got(q,radius),correct(q,radius);
        Stats stats;
        db.search(got,stats);
        for(auto p:truth)if(p.x>=0)correct.add(p);
        require(got==correct);
        checks++;
    };
    // Kill the owning process after a packed insert and a newer committed move.
    auto pid=fork();require(pid>=0);
    if(!pid){
        Background db(dir,1,0,0,1000,4,1,8);
        db.apply(array{Point{Side-2,0,n}});
        db.drain();
        require(db.counts()[1]==1);
        db.apply(array{Point{0,Side-2,n}});
        _exit(0);
    }
    int status;
    require(waitpid(pid,&status,0)==pid && status==0);
    truth[n]={0,Side-2,n};
    mt19937 rng(17);
    for(unsigned duty:{0,3,100}){
        Background db(dir,2,0,duty,500,4,1,8);
        check(db,{0,Side-2,0},0);check(db,{Side-2,0,0},0);
        for(int batch=0;batch<80;batch++){
            array<Point,16> changes;
            for(auto& p:changes){
                int id=rng()%2?n+int(rng()%80):int(rng()%128);
                p={int(rng()%Side),int(rng()%Side),id};
                if(rng()%3==0)p.x=-1;
                truth[id]=p;
            }
            db.apply(changes);
            if(batch%8==0)db.drain();
            for(auto p:changes)if(p.x>=0)check(db,p,0);
            check(db,{Side/2,Side/2,0},2*Side);
        }
        db.drain();
        require(db.status().merges>0 && db.status().eligible==0);
    }
    {
        Background db(dir,2,2,0,1000,4,1,8);
        Point a{1,1,n+5},b{Side-1,Side-1,n+6};
        db.apply(array{a,a});db.apply(array{a});db.apply(array{b});
        db.drain();
        require(db.status().merges==0);
        db.apply(array{b});
        db.drain();
        require(db.status().merges==1 && db.status().queued==1);
        truth[a.id]=a;truth[b.id]=b;
    }
    {
        // Concurrent readers may see either committed position, never a partial batch.
        Background db(dir,1,0,3,500,4,1,8);
        Point left{33333,33333,n+10},right{33334,33333,n+11};
        db.apply(array{left,right});
        atomic<bool> start=false;
        thread reader([&]{
            while(!start.load())this_thread::yield();
            for(int j=0;j<500;j++){
                Stats stats;
                Top t(left,1);
                db.search(t,stats);
                require(t.n==2 && t.hits[0].first==0 && t.hits[1].first==1);
                require((t.hits[0].second==left.id && t.hits[1].second==right.id) ||
                        (t.hits[0].second==right.id && t.hits[1].second==left.id));
            }
        });
        start=true;
        for(int j=0;j<100;j++){
            swap(left.id,right.id);
            db.apply(array{left,right});
        }
        reader.join();
        db.drain();
        truth[left.id]=left;truth[right.id]=right;
    }
    Mixed reopened(dir,4,1,8);
    for(auto p:truth)if(p.x>=0 && (p.id>=n || p.id<128))check(reopened,p,0);
    printf("%d scan comparisons passed\n",checks);
}
