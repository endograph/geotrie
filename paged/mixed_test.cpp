#include "mixed.h"
#include <sys/wait.h>
using namespace paged;
int main(int argc,char** argv){
    if(argc!=2)return 2;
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
        Mixed db(dir,4,1,8);db.apply(first);
        _exit(0);
    }
    int status;
    require(waitpid(child,&status,0)==child && status==0);
    for(auto p:first)truth[p.id]=p;
    mt19937 g(73);
    for(int run=0;run<3;run++){
        Mixed db(dir,4,1,8);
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
        require(db.viewHits>0 && db.evictions>0);
    }
    printf("%d scan comparisons passed\n",checks);
}
