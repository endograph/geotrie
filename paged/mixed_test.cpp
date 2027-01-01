#include "mixed.h"
#include <sys/wait.h>
using namespace paged;
int main(int argc,char** argv){
    if(argc!=3)return 2;
    unsigned trigger=stoul(argv[2]);
    string dir=argv[1];
    build(dir,4);
    vector<Point> truth;
    for(int s=0;s<4;s++){
        Shard shard(dir,s,1);
        Stats stats;
        for(unsigned i=0;i<shard.h.pages;i++){
            auto& page=shard.load(i,stats);
            for(unsigned j=0;j<page.count;j++){
                require(page.rows[j].id==int(truth.size()));
                truth.push_back(page.rows[j]);
            }
        }
    }
    int n=truth.size(),checks=0;
    truth.resize(n+128,{-1,0,0});
    // A committed writer exits without closing the connection.
    pid_t child=fork();
    require(child>=0);
    array<Point,3> first={Point{Side-1,0,0},Point{-1,0,1},Point{0,0,n}};
    if(!child){
        Mixed db(dir,4,1,8,trigger?1:0);db.apply(first);
        if(trigger)require(db.merges==1);
        _exit(0);
    }
    int status;
    require(waitpid(child,&status,0)==child && status==0);
    for(auto p:first)truth[p.id]=p;
    mt19937 g(73);
    for(int run=0;run<3;run++){
        Mixed db(dir,4,1,8,run==2?0:trigger);
        Stats s;
        auto check=[&](Point q,int radius){
            Top a(q,radius),b(q,radius);
            db.search(a,s);
            for(auto p:truth)if(p.x>=0)b.add(p);
            require(a==b);checks++;
        };
        for(int i=0;i<4;i++){check({0,0,0},0);check({Side-1,0,0},0);}
        for(int i=0;i<100;i++){
            array<Point,16> batch;
            for(auto& p:batch){
                int id=g()%2?int(g()%64):int(g()%truth.size());
                p={int(g()%Side),int(g()%Side),id};
                if(g()%3==0)p={0,0,id};
                if(g()%6==0)p.x=-1;
                truth[id]=p;
            }
            db.apply(batch);
            for(auto p:batch)if(p.x>=0)check(p,0);
            check({0,0,0},0);
            check({Side/2,Side/2,0},Side*2);
            check({int(g()%Side),int(g()%Side),0},20000);
        }
        if(trigger && run<2)require(db.merges>0 && db.retired>0);
        require(db.viewHits>0 && db.evictions>0);
    }
    if(trigger){
        // A packed insert moves across regions, then is deleted, then returns.
        // Reopen between each step with scheduling off. Force a hot-slot collision.
        Point a{12345,12345,n+200},b{Side-7,Side-7,n+200};
        for(auto next:array<Point,4>{a,b,Point{-1,0,a.id},a}){
            {
                Mixed db(dir,1,1,8,1);
                db.apply(array{next});
                require(db.merges==1);
                db.apply(array{Point{Side/2,0,n+201}});
            }
            Mixed db(dir,1,1,8);
            for(auto p:array{a,b}){
                Stats stats;
                Top t(p,0);
                db.search(t,stats);
                bool seen=false;
                for(int i=0;i<t.n;i++)seen|=t.hits[i].second==a.id;
                require(seen==(next.x==p.x));
            }
        }
        // Keep a busy cell unpacked until two unrelated commits have passed.
        Mixed db(dir,4,1,8,2,2);
        db.apply(array{a,a});
        db.apply(array{a});
        db.apply(array{b});
        require(db.merges==0);
        db.apply(array{Point{0,Side-1,n+202}});
        require(db.merges==1);
    }
    printf("%d scan comparisons passed\n",checks);
}
