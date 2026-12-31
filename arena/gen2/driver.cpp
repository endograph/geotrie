#include "api.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>
using namespace std;
using Clock=chrono::steady_clock;
using Answer=array<uint32_t,10>;
void* control(const Point*,size_t,int);
void release(void*);
void lookup(void*,const Point&,uint32_t*);
#ifdef BASELINE
extern "C" void* build(const Point* p,size_t n){return control(p,n,16);}
extern "C" void destroy(void* s){release(s);}
extern "C" void nearest(void* s,const Point& q,uint32_t* out){lookup(s,q,out);}
#endif
Answer scan(const vector<Point>& p,Point q){
    using Hit=pair<double,uint32_t>;
    array<Hit,10> best;
    best.fill({10.,0});
    for(auto& x:p){
        Hit h{dist2(q,x),x.id};
        if(h<best.back()){
            int j=9;
            while(j && h<best[j-1]){best[j]=best[j-1]; --j;}
            best[j]=h;
        }
    }
    Answer a;
    for(int j=0;j<10;j++) a[j]=best[j].second;
    return a;
}
void edges(){
    for(int n:{10,11,129,4096}){
        vector<Point> p;
        for(int i=0;i<n;i++){
            double t=(i%3-1)*1e-12;
            p.push_back({cos(t),sin(t),0,uint32_t(0xffffffffu-i*101u)});
        }
        p.back().id=0;
        auto s=build(p.data(),p.size());
        for(Point q:vector<Point>{{0,0,1,0},{-1,0,0,0},{1,0,0,0},{0,1,0,0}}){
            Answer a{};
            nearest(s,q,a.data());
            if(a!=scan(p,q)) throw runtime_error("edge mismatch n="+to_string(n));
        }
        destroy(s);
    }
}
Point sample(mt19937_64& rng,int mode,uint32_t id){
    auto u=[&](){return generate_canonical<double,53>(rng);};
    normal_distribution<double> gauss;
    double a=asin(2*u()-1), b=6.283185307179586*u();
    if(mode==1 && u()<.9){
        int city=int(u()*24);
        a=.9*sin(4.7*city)+.001*gauss(rng);
        b=3.141592653589793+city*2.4+.001*gauss(rng);
    } else if(mode==2){
        a=(int(u()*20)-10)*.03+.000003*gauss(rng);
        b=3.1+.4*u();
    }
    return {cos(a)*cos(b),cos(a)*sin(b),sin(a),id};
}
int main(int argc,char** argv){
    size_t n=stoull(argv[1]);
    if(n<10 || n>10000000) return 2;
    mt19937_64 rng(stoull(argv[2]));
#ifndef BASELINE
    edges();
#endif
    cout<<"shape,n,engine,build_ms,p50_ns,p99_ns,mean_ns"<<endl;
    for(int m=0;m<3;m++){
        vector<Point> p,q;
        for(size_t i=0;i<n;i++) p.push_back(sample(rng,m,uint32_t(i*2654435761u)));
        for(int i=0;i<12000;i++) q.push_back(sample(rng,m,0));
        vector<Answer> truth(q.size());
        // Separate untimed reference. Cross-check a subset by full scan.
        void* ref=control(p.data(),n,16);
        for(size_t i=0;i<q.size();i++){
            lookup(ref,q[i],truth[i].data());
            if(i<32 && scan(p,q[i])!=truth[i]) throw runtime_error("control mismatch");
        }
        release(ref);
        vector<int> order={8,16,32,64};
#ifndef BASELINE
        order.push_back(0);
#endif
        mt19937_64 order_rng(stoull(argv[2])+m);
        shuffle(order.begin(),order.end(),order_rng);
        for(int leaf:order){
            auto start=Clock::now();
            void* s=leaf?control(p.data(),n,leaf):build(p.data(),n);
            double ms=chrono::duration<double,milli>(Clock::now()-start).count();
            auto f=leaf?lookup:nearest;
            vector<long long> times;
            times.reserve(10000);
            for(size_t i=0;i<q.size();i++){
                Answer a{};
                auto t=Clock::now();
                f(s,q[i],a.data());
                auto dt=chrono::duration_cast<chrono::nanoseconds>(Clock::now()-t).count();
                if(a!=truth[i] && a!=scan(p,q[i])) throw runtime_error("wrong IDs at "+to_string(i));
                if(i>=2000) times.push_back(dt);
            }
            // Clock a second pass as a whole to resolve sub-tick differences.
            // Each query is still a separate call. Validate outside the timer.
            vector<Answer> answers(10000);
            auto begin=Clock::now();
            for(size_t i=0;i<answers.size();++i) f(s,q[2000+i],answers[i].data());
            double mean=chrono::duration<double,nano>(Clock::now()-begin).count()/answers.size();
            for(size_t i=0;i<answers.size();++i)
                if(answers[i]!=truth[2000+i] && answers[i]!=scan(p,q[2000+i]))
                    throw runtime_error("second pass mismatch");
            if(leaf) release(s); else destroy(s);
            sort(times.begin(),times.end());
            cout<<array{"sphere","urban","roads"}[m]<<','<<n<<','
                <<(leaf?"nano"+to_string(leaf):"entry")<<','<<ms<<','<<times[4999]<<','<<times[9899]<<','<<mean<<endl;
        }
    }
}
