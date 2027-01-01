#pragma once
#include "../mutable/tree.h"
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>
#include <random>
#include <string>
#include <sys/stat.h>
using namespace moving;
using namespace std;
namespace paged {
inline void require(bool ok){if(!ok)throw runtime_error("paged index invariant failed");}
struct alignas(4096) Page { Point rows[340]; uint32_t count; };
static_assert(sizeof(Page)==4096);
struct Header {uint32_t magic,grid,pages,points;};
constexpr uint32_t Magic=0x47543201;
inline string path(const string& dir,int id){return dir+"/"+to_string(id)+".gt";}
inline void build(const string& dir,int grid){
    require(grid>=4 && grid<=256 && (grid&(grid-1))==0);
    mt19937 rng(42);
    int id=0;
    for(int shard=0;shard<4;shard++){
        auto f=fopen(path(dir,shard).c_str(),"wb");
        if(!f)throw runtime_error("cannot create shard");
#ifdef __APPLE__
        require(fcntl(fileno(f),F_NOCACHE,1)==0);
#endif
        Header h{Magic,uint32_t(grid),0,0};
        vector<uint32_t> offsets(grid*grid+1);
        long start=((sizeof(h)+offsets.size()*4+4095)/4096)*4096;
        require(fseek(f,start,SEEK_SET)==0);
        int w=Side/2/grid;
        for(int i=0;i<grid*grid;i++){
            int x=i%grid,y=i/grid;
            // Dense central patch in each region. Sparse cells elsewhere include holes.
            int pages=(x>=grid/2 && x<grid/2+grid/4 && y>=grid/2 && y<grid/2+grid/4)?4:(rng()%20!=0);
            if(i==0 || i==grid*grid-1)pages=1;
            for(int j=0;j<pages;j++){
                Page p{};
                p.count=280+rng()%61;
                for(unsigned k=0;k<p.count;k++){
                    int u=(shard&1)*Side/2+x*w+int(rng()%w);
                    int v=(shard>>1)*Side/2+y*w+int(rng()%w);
                    if(i==0 && k<16){u=(shard&1)*Side/2;v=(shard>>1)*Side/2;}
                    if(i==grid*grid-1 && k==0){u=(1+(shard&1))*Side/2-1;v=(1+(shard>>1))*Side/2-1;}
                    p.rows[k]={u,v,id++};
                }
                require(fwrite(&p,sizeof(p),1,f)==1);
                h.points+=p.count;
                h.pages++;
            }
            offsets[i+1]=h.pages;
        }
        rewind(f);
        require(fwrite(&h,sizeof(h),1,f)==1 && fwrite(offsets.data(),4,offsets.size(),f)==offsets.size());
        require(fflush(f)==0 && fsync(fileno(f))==0 && fclose(f)==0);
    }
    fprintf(stderr,"%d points\n",id);
}
struct Cell {
    int x,y,w,index;
    int64_t lower;
};
inline array<Cell,4> split(int x,int y,int w,Point q){
    int h=w/2;
    array<Cell,4> a;
    for(int i=0;i<4;i++){
        int u=x+(i&1)*h,v=y+(i>>1)*h;
        a[i]={u,v,h,i,square(q.x-clamp(q.x,u,u+h-1))+square(q.y-clamp(q.y,v,v+h-1))};
    }
    sort(a.begin(),a.end(),[](auto a,auto b){return a.lower<b.lower;});
    return a;
}
struct Stats {int reads=0,hits=0,calls=0;uint64_t candidates=0,visited=0;};
struct Shard {
    int fd;
    Header h{};
    vector<uint32_t> offsets,tags;
    unique_ptr<Page[]> cache;
    long base;
    int ox,oy,w;
    Shard(const string& dir,int id,int slots):tags(slots,UINT32_MAX),cache(new Page[slots]),
        ox((id&1)*Side/2),oy((id>>1)*Side/2){
        fd=open(path(dir,id).c_str(),O_RDONLY);
        require(fd>=0 && slots>0 && pread(fd,&h,sizeof(h),0)==sizeof(h));
        require(h.magic==Magic && h.grid>=4 && h.grid<=256 && !(h.grid&(h.grid-1)));
        w=Side/2/h.grid;
        offsets.resize(h.grid*h.grid+1);
        long bytes=offsets.size()*4;
        require(pread(fd,offsets.data(),bytes,sizeof(h))==bytes);
        base=(sizeof(h)+bytes+4095)/4096*4096;
        require(offsets.front()==0 && offsets.back()==h.pages && is_sorted(offsets.begin(),offsets.end()));
        require(lseek(fd,0,SEEK_END)==base+long(h.pages)*4096);
#ifdef __APPLE__
        require(fcntl(fd,F_NOCACHE,1)==0);
        require(fcntl(fd,F_RDAHEAD,0)==0);
#elif defined(__linux__)
        require(fcntl(fd,F_SETFL,fcntl(fd,F_GETFL)|O_DIRECT)==0);
#endif
    }
    ~Shard(){close(fd);}
    const Page& load(uint32_t n,Stats& stats){
        size_t slot=(uint64_t(n*2654435761u)*tags.size())>>32;
        auto& p=cache[slot];
        if(tags[slot]!=n){
            require(pread(fd,&p,sizeof(Page),base+long(n)*4096)==4096 && p.count<=340);
            tags[slot]=n;
            stats.reads++;
        }else stats.hits++;
        return p;
    }
    template<class F> void visitCells(Cell c,Top& t,F& leaf){
        if(c.w==w){
            int i=(c.y-oy)/w*h.grid+(c.x-ox)/w;
            leaf(i);
        }else for(auto child:split(c.x,c.y,c.w,t.q)){
            if(child.lower>t.limit)break;
            visitCells(child,t,leaf);
        }
    }
    void search(Top& t,Stats& s){
        ++s.calls;
        auto leaf=[&](int i){
            for(auto j=offsets[i];j<offsets[i+1];j++){
                auto& p=load(j,s);
                for(unsigned k=0;k<p.count;k++)t.add(p.rows[k]);
            }
        };
        visitCells({ox,oy,Side/2,0,0},t,leaf);
    }
};
}
