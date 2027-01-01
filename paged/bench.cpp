#include "engine.h"
#include "../mutable/memory.h"
#include <chrono>
#include <sys/socket.h>
#include <sys/wait.h>
using namespace paged;
using Clock=chrono::steady_clock;
struct Reply {Top top;Stats stats;long high;};
template<class T> void exchangeBytes(int fd,T& obj,bool send){
    static_assert(is_trivially_copyable_v<T>);
    size_t off=0;
    while(off<sizeof(T)){
        char* ptr=reinterpret_cast<char*>(&obj)+off;
        auto n=send?write(fd,ptr,sizeof(T)-off):read(fd,ptr,sizeof(T)-off);
        if(n<0 && errno==EINTR)continue;
        require(n>0);
        off+=n;
    }
}
struct Wire {
    Point q;
    int n;
    int64_t limit,distances[10];
    int ids[10];
    Stats stats;
    long high;
};
void exchangeBytes(int fd,Reply& r,bool send){
    Wire w{};
    if(send){
        w.q=r.top.q;w.n=r.top.n;w.limit=r.top.limit;
        for(int i=0;i<w.n;i++){w.distances[i]=r.top.hits[i].first;w.ids[i]=r.top.hits[i].second;}
        w.stats=r.stats;w.high=r.high;
    }
    exchangeBytes(fd,w,send);
    if(!send){
        require(w.n>=-1 && w.n<=10);
        r.top.q=w.q;r.top.n=w.n;r.top.limit=w.limit;
        for(int i=0;i<w.n;i++)r.top.hits[i]={w.distances[i],w.ids[i]};
        r.stats=w.stats;r.high=w.high;
    }
}
void exchangeBytes(int fd,Top& t,bool send){
    Reply r{t,{},0};
    exchangeBytes(fd,r,send);
    if(!send)t=r.top;
}
struct Router {
    unique_ptr<Shard> local[4];
    int sockets[4]{};
    pid_t workers[4]{};

    bool remote;
    Router(string dir,int slots,bool remote):remote(remote){
        for(int i=0;i<4;i++){
            if(!remote){local[i]=make_unique<Shard>(dir,i,slots);continue;}
            int pair[2];
            require(socketpair(AF_UNIX,SOCK_STREAM,0,pair)==0);
            workers[i]=fork();
            require(workers[i]>=0);
            if(!workers[i]){
                for(int j=0;j<i;j++)close(sockets[j]);
                close(pair[0]);
                Shard shard(dir,i,slots);
                int ready=1;
                exchangeBytes(pair[1],ready,true);
                for(;;){
                    Reply r{Top({},0),{},0};
                    exchangeBytes(pair[1],r.top,false);
                    if(r.top.n<0)_exit(0);
                    if(r.top.limit<0)r.high=peak();
                    else shard.search(r.top,r.stats);
                    exchangeBytes(pair[1],r,true);
                }
            }
            close(pair[1]);sockets[i]=pair[0];
            int ready;
            exchangeBytes(pair[0],ready,false);
            require(ready==1);
        }
    }
    ~Router(){
        if(remote)for(int i=0;i<4;i++){
            Top t({},0);t.n=-1;
            exchangeBytes(sockets[i],t,true);close(sockets[i]);
            int status;
            if(waitpid(workers[i],&status,0)<0 || status)abort();
        }
    }
    long workerPeak(){
        long sum=0;
        if(remote)for(int fd:sockets){
            Reply r{Top({},0),{},0};
            r.top.limit=-1;
            exchangeBytes(fd,r.top,true);
            exchangeBytes(fd,r,false);
            sum+=r.high;
        }
        return sum;
    }
    void search(Top& t,Stats& s){
        for(auto c:split(0,0,Side,t.q)){
            if(c.lower>t.limit)break;
            if(!remote)local[c.index]->search(t,s);
            else {
                int fd=sockets[c.index];
                exchangeBytes(fd,t,true);
                Reply r{Top({},0),{},0};
                exchangeBytes(fd,r,false);
                t=r.top;
                s.calls+=r.stats.calls;s.hits+=r.stats.hits;s.reads+=r.stats.reads;
            }
        }
    }
};
uint64_t digest(uint64_t h,const Top& t){
    h=h*31+t.n;
    for(int j=0;j<t.n;j++)h=h*71+t.hits[j].first*19+t.hits[j].second;
    return h;
}
Top query(mt19937& g,int mode){
    auto axis=[&](){return int(g()%Side);};
    Point p{axis(),axis(),-1};
    if(mode==1)p={Side/4+axis()%8192,Side/4+axis()%8192,-1};
    if(mode==2)p={Side/2+axis()%64-32,Side/2+axis()%64-32,-1};
    return Top(p,array{1000,5000,20000}[g()%3]);
}
void verify(const string& dir,Router& router,int count){
    vector<Top> truth;
    for(Point p:vector<Point>{{0,0,-1},{Side/2,Side/2,-1},{Side-1,Side-1,-1},{Side/2-1,Side/2,-1}}){
        truth.emplace_back(p,0);truth.emplace_back(p,Side*2);
    }
    mt19937 g(73);
    for(int i=0;i<count;i++)truth.push_back(query(g,i%3));
    vector<Top> got=truth;
    Stats stats;
    for(auto& t:got)router.search(t,stats);
    // Independent exhaustive scan ignores the spatial directory and traversal.
    for(int i=0;i<4;i++){
        auto f=fopen(path(dir,i).c_str(),"rb");
        Header h{};
        require(f && fread(&h,sizeof(h),1,f)==1);
        require(fseek(f,(sizeof(h)+4*(h.grid*h.grid+1)+4095)/4096*4096,SEEK_SET)==0);
        Page p;
        for(unsigned j=0;j<h.pages;j++){
            require(fread(&p,sizeof(p),1,f)==1 && p.count<=340);
            for(auto& t:truth)for(unsigned k=0;k<p.count;k++)t.add(p.rows[k]);
        }
        fclose(f);
    }
    require(got==truth);
    fprintf(stderr,"%zu exhaustive checks passed\n",truth.size());
}
int main(int argc,char** argv){
    if(argc!=6)return 2;
    string dir=argv[1];
    int mib=stoi(argv[2]),n=stoi(argv[4]),checks=stoi(argv[5]);
    require(string(argv[3])=="workers" || string(argv[3])=="local");
    require(mib>0 && mib<=1024 && n>0);
    Router router(dir,mib*64,string(argv[3])=="workers");
    if(checks<0){verify(dir,router,-checks);return 0;}
    for(int mode=0;mode<3;mode++){
        mt19937 g(81073);
        vector<double> latency;
        latency.reserve(n);
        Stats s;
        uint64_t hash=0;
        int many=0;
        for(int i=0;i<n;i++){
            auto t=query(g,mode);
            auto before=s.calls;
            auto start=Clock::now();
            router.search(t,s);
            latency.push_back(chrono::duration<double,micro>(Clock::now()-start).count());
            many+=s.calls-before>1;
            hash=digest(hash,t);
        }
        sort(latency.begin(),latency.end());
        printf("%s,%d,%s,%d,%.3f,%.3f,%d,%d,%d,%d,%ld,%ld,%llu\n",argv[3],mib,
            array{"global","hot","corner"}[mode],n,latency[(n-1)/2],latency[(99*n-1)/100],
            s.reads,s.hits,s.calls,many,peak(),router.workerPeak(),(unsigned long long)hash);
        fflush(stdout);
    }
    if(checks)verify(dir,router,checks);
}
