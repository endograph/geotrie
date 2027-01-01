// Where a durable write goes: our code or the disk, and fsync or a full flush.
#include "../../../paged/native.h"
#include <sys/resource.h>
#include <chrono>
#include <cstdio>
#include <random>
using namespace paged;
static double now(){return chrono::duration<double>(chrono::steady_clock::now().time_since_epoch()).count();}
static double cpu(){rusage r;getrusage(RUSAGE_SELF,&r);return double(r.ru_utime.tv_sec)+double(r.ru_utime.tv_usec)*1e-6;}
int main(int,char** v){
    string dir=v[1];build(dir,4);
    mt19937 g(1);vector<array<Point,64>> w(6000);
    for(auto& a:w)for(auto& p:a)p={int(g()%Side),int(g()%Side),int(g()%1000000)};
    {
        Native db(dir,8);double c=cpu(),s=now();
        for(auto& x:w)db.apply(x);
        db.checkpoint();
        printf("384,000 moves: %.2f s, of which %.2f s in our code on all threads\n",now()-s,cpu()-c);
    }
    native_detail::File f(dir+"/flush",O_CREAT|O_WRONLY|O_APPEND);
    for(int full=0;full<2;full++){
        int n=full?200:2000;double s=now();
        for(int i=0;i<n;i++){f.writeAll(w[0].data(),784-16);if(full)require(fcntl(f.fd,F_FULLFSYNC)==0);else f.sync();}
        printf("%s: %.0f us a batch\n",full?"F_FULLFSYNC":"fsync",(now()-s)*1e6/n);
    }
}
