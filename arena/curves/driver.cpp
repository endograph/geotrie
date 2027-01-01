#include <array>
#include "reference.h"
#include <cmath>
#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>
namespace lab {
using namespace std;
using Clock=chrono::steady_clock;
using Wide=__uint128_t;
double elapsed(Clock::time_point t) {
    return chrono::duration<double,nano>(Clock::now()-t).count();
}
void check(bool ok,const char* message) { if(!ok) throw runtime_error(message); }
bool same(XY a,XY b) { return a.x==b.x && a.y==b.y; }
bool contains(Box b,XY p) {
    return b.lo.x<=p.x && p.x<=b.hi.x && b.lo.y<=p.y && p.y<=b.hi.y;
}
bool intersects(Box b,Window w) {
    auto gap=[](U x,U l,U h){return x<l?l-x:x>h?x-h:0;};
    U x=gap(w.center.x,b.lo.x,b.hi.x),y=gap(w.center.y,b.lo.y,b.hi.y);
    return x<=w.radius && y<=w.radius && x*x<=U(w.radius)*w.radius-y*y;
}
void extend(Box& a,Box b) {
    a.lo.x=min(a.lo.x,b.lo.x); a.lo.y=min(a.lo.y,b.lo.y);
    a.hi.x=max(a.hi.x,b.hi.x); a.hi.y=max(a.hi.y,b.hi.y);
}
struct Fixture {
    vector<XY> points;
    vector<Window> training,test;
    Fixture(size_t n,int shape,U seed) {
        mt19937_64 rng(seed);
        auto u=[&]{return generate_canonical<double,53>(rng);};
        normal_distribution<double> normal;
        auto coord=[](double x){return uint32_t(clamp(x*4294967296.,0.,4294967295.));};
        XY centers[24];
        for(auto& c:centers) c={coord(.1+.8*u()),coord(.1+.8*u())};
        auto draw=[&](int mode){
            double x=u(),y=u();
            if(mode==1) {
                auto c=centers[rng()%24];
                x=ldexp(c.x,-32)+.012*normal(rng);
                y=ldexp(c.y,-32)+.012*normal(rng);
            } else if(mode==2) {
                y=.05+.058*(rng()%16)+.012*sin(20*x)+.0001*normal(rng);
                if(rng()%4==0) swap(x,y);
            } else if(mode==3) {
                y=.5+.24*sin(8*x)+.08*cos(39*x)+.022*normal(rng);
            }
            return XY{coord(x),coord(y)};
        };
        for(size_t i=0;i<n;++i) points.push_back(draw(shape));
        auto query=[&](bool shift){
            auto c=draw(shift && rng()%2?0:shape);
            double r=pow(10.,-3.5+2*u())*(shift?2:1);
            return Window{c,coord(r)};
        };
        for(int i=0;i<2048;++i) training.push_back(query(false));
        for(bool shift:{false,true}) for(int i=0;i<1024;++i) test.push_back(query(shift));
    }
};
template<class Codec> void verify(const Codec& c,const Codec& repeat,const Fixture& f) {
    mt19937_64 rng(2027);
    for(int i=0;i<512;++i) {
        U k=i<4?U(i)*0x5555555555555555ULL:rng();
        XY p=i<4?XY{(i&1)?UINT32_MAX:0u,(i&2)?UINT32_MAX:0u}:
             i%2?f.points[rng()%f.points.size()]:c.point(k);
        if(i>=4 && i%2==0) check(c.key(p)==k,"key inversion");
        k=c.key(p);
        check(c.key(p)==repeat.key(p) && same(c.point(k),p),"determinism or inversion");
        for(unsigned d=0;d<=64;++d) {
            Box b=c.box(k,d);
            U mask=d==64?0:UINT64_MAX>>d;
            Box alt=c.box(k^mask,d);
            check(same(alt.lo,b.lo)&&same(alt.hi,b.hi)&&contains(b,p),"prefix containment");
            check(Wide(U(b.hi.x)-b.lo.x+1)*(U(b.hi.y)-b.lo.y+1)==(Wide(1)<<(64-d)),"prefix area");
            check(((c.key(b.lo)^k)&~mask)==0 && ((c.key(b.hi)^k)&~mask)==0,"prefix corners");
        }
    }
}
struct Record {XY p; size_t id;};
struct Packed {
    vector<Record> rows;
    vector<vector<Box>> levels;
    Packed(const Fixture& f,vector<pair<U,size_t>>& keys) {
        sort(keys.begin(),keys.end());
        for(auto [k,i]:keys) rows.push_back({f.points[i],i});
        size_t count=rows.size();
        do {
            size_t fan=levels.empty()?64:8;
            vector<Box> next;
            for(size_t i=0;i<count;i+=fan) {
                Box b{{UINT32_MAX,UINT32_MAX},{0,0}};
                for(size_t j=i;j<min(i+fan,count);++j)
                    extend(b,levels.empty()?Box{rows[j].p,rows[j].p}:levels.back()[j]);
                next.push_back(b);
            }
            count=next.size(); levels.push_back(std::move(next));
        } while(count>1);
    }
    struct Stats {size_t pages=0,runs=0,next=SIZE_MAX;};
    void visit(Window w,size_t level,size_t i,Stats& s,vector<size_t>& hits) const {
        if(!intersects(levels[level][i],w)) return;
        if(level) {
            for(size_t j=i*8;j<min(i*8+8,levels[level-1].size());++j)
                visit(w,level-1,j,s,hits);
            return;
        }
        ++s.pages;
        if(i!=s.next) ++s.runs;
        s.next=i+1;
        for(size_t j=i*64;j<min(i*64+64,rows.size());++j)
            if(intersects({rows[j].p,rows[j].p},w)) hits.push_back(rows[j].id);
    }
};
using Truth=vector<vector<size_t>>;
template<class T> T p95(vector<T>& v) {
    sort(v.begin(),v.end());
    return v[(95*v.size()-1)/100];
}
template<class Codec>
void measure(string shape,string name,const Fixture& f,Truth& truth,
             const Codec& c,const Codec& repeat,double ms=0,size_t mem=0) {
    verify(c,repeat,f);
    vector<pair<U,size_t>> keys(f.points.size());
    auto start=Clock::now();
    for(size_t i=0;i<keys.size();++i) keys[i]={c.key(f.points[i]),i};
    double enc=elapsed(start)/keys.size();
    for(auto [k,i]:keys) check(same(c.point(k),f.points[i]),"data inversion");
    Packed index(f,keys);
    vector<size_t> hits;
    hits.reserve(f.points.size());
    for(size_t split=0;split<2;++split) {
        vector<size_t> pages,runs;
        vector<double> times,aspect;
        for(size_t i=1024*split;i<1024*(split+1);++i) {
            Window w=f.test[i];
            hits.clear();
            Packed::Stats s;
            auto t=Clock::now();
            index.visit(w,index.levels.size()-1,0,s,hits);
            times.push_back(elapsed(t));
            pages.push_back(s.pages); runs.push_back(s.runs);
            auto b=c.box(c.key(w.center),16);
            aspect.push_back(ldexp(double(max(b.hi.x-b.lo.x,b.hi.y-b.lo.y))+1,-24));
            sort(hits.begin(),hits.end());
            if(name=="morton") {
                if(i%128==0) {
                    vector<size_t> scan;
                    for(size_t j=0;j<f.points.size();++j) {
                        auto p=f.points[j];
                        long long x=(long long)p.x-w.center.x,y=(long long)p.y-w.center.y;
                        if(__int128_t(x)*x+__int128_t(y)*y<=Wide(w.radius)*w.radius) scan.push_back(j);
                    }
                    check(scan==hits,"scan mismatch");
                }
                truth[i]=hits;
            } else check(truth[i]==hits,"search mismatch");
        }
        cout<<shape<<','<<name<<','<<(split?"shifted":"matched")<<','<<keys.size()<<','
            <<ms<<','<<mem<<','<<enc<<','<<p95(pages)<<','<<p95(runs)<<','
            <<p95(times)<<','<<p95(aspect)<<'\n';
    }
}
#ifndef REFERENCES
struct Entry {
    Model* m;
    explicit Entry(const Fixture& f):m(curve::compile(f.points.data(),f.points.size(),
                                          f.training.data(),f.training.size())){}
    ~Entry(){curve::release(m);}
    U key(XY p) const {return curve::encode(m,p);}
    XY point(U k) const {return curve::decode(m,k);}
    Box box(U k,unsigned d) const {return curve::bounds(m,k,d);}
};
#endif
void run(size_t n,U seed) {
    check(n>0,"empty data");
    cout<<"shape,curve,queries,n,compile_ms,model_bytes,encode_ns,p95_pages,p95_runs,p95_search_ns,p95_span16\n";
    for(int i=0;i<4;++i) {
        string shape=array<string,4>{"uniform","cities","roads","coast"}[i];
        Fixture f(n,i,seed+i);
        Truth truth(f.test.size());
        measure(shape,"morton",f,truth,Fixed<false>{},Fixed<false>{});
        measure(shape,"hilbert",f,truth,Fixed<true>{},Fixed<true>{});
#ifndef REFERENCES
        auto start=Clock::now();
        Entry entry(f);
        double ms=elapsed(start)/1e6;
        Entry repeat(f);
#ifdef CHECK_FIXED_HILBERT
        for(auto p:f.points)
            check(entry.key(p)==Fixed<true>{}.key(p),"fixed Hilbert key mismatch");
#endif
        measure(shape,"entry",f,truth,entry,repeat,ms,curve::bytes(entry.m));
#endif
    }
}
}
int main(int argc,char** argv) {
    if(argc!=3) return 2;
    lab::run(std::stoull(argv[1]),std::stoull(argv[2]));
}
