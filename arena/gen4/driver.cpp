#include "api.h"
#include "nanoflann.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <unordered_map>
#include <vector>
using namespace std;
using namespace g4;
using Clock4 = chrono::steady_clock;
using Answer4 = vector<uint32_t>;
struct Data {
    vector<Point> p;
    vector<Tags> t;
    void add(Point x, Tags w) { p.push_back(x); t.push_back(w); }
    Answer4 scan(const Query& q) const {
        vector<pair<double,uint32_t>> hits;
        for (size_t i=0;i<p.size();++i) {
            auto& w=t[i].words;
            if (!q.term.empty() && find(w,w+3,q.term)==w+3) continue;
            double d=dist2(q.center,p[i]);
            if (d<=q.radius2) hits.emplace_back(d,p[i].id);
        }
        size_t n=min<size_t>(10,hits.size());
        partial_sort(hits.begin(),hits.begin()+n,hits.end());
        Answer4 out;
        for(size_t i=0;i<n;++i) out.push_back(hits[i].second);
        return out;
    }
};
struct Cloud4 {
    const vector<Point>& v;
    size_t kdtree_get_point_count() const {return v.size();}
    double kdtree_get_pt(size_t i,size_t a) const {
        auto& p=v[i]; return a==0?p.x:a==1?p.y:p.z;
    }
    template<class T> bool kdtree_get_bbox(T&) const {return false;}
};
using KD=nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double,Cloud4>,Cloud4,3>;
struct Partition {
    vector<Point> copy;
    Cloud4 cloud{copy};
    unique_ptr<KD> kd;
    void init(int leaf) {
        kd=make_unique<KD>(3,cloud,nanoflann::KDTreeSingleIndexAdaptorParams(leaf));
    }
    size_t bytes() {
        return sizeof(*this)+sizeof(KD)+kd->usedMemory(*kd)+copy.capacity()*sizeof(Point);
    }
    size_t get(const Query& q,uint32_t* out) const {
        double x[]={q.center.x,q.center.y,q.center.z}, ds[10];
        uint32_t ix[10];
        size_t n=isinf(q.radius2)?kd->knnSearch(x,10,ix,ds):
            kd->rknnSearch(x,10,ix,ds,nextafter(q.radius2,INFINITY));
        for(size_t i=0;i<n;++i) out[i]=cloud.v[ix[i]].id;
        return n;
    }
};
struct Reference {
    Partition all;
    unordered_map<Token,Partition> terms;
    Reference(const Data& d,int leaf):all{{},{d.p},{}} {
        all.init(leaf);
        for(size_t i=0;i<d.p.size();++i) {
            auto w=d.t[i].words;
            for(int j=0;j<3;++j)
                if(find(w,w+j,w[j])==w+j) terms[w[j]].copy.push_back(d.p[i]);
        }
        for(auto& [k,v]:terms) v.init(leaf);
    }
    size_t bytes() {
        size_t b=all.bytes()+terms.bucket_count()*sizeof(void*);
        for(auto& [k,v]:terms) b+=v.bytes()+sizeof(Token);
        return b;
    }
    size_t get(const Query& q,uint32_t* out) const {
        if(q.term.empty()) return all.get(q,out);
        auto it=terms.find(q.term);
        return it==terms.end()?0:it->second.get(q,out);
    }
};
#ifndef CONTROL_ONLY
struct Entry4 {
    void* s;
    Entry4(const Data& d):s(g4::create(d.p.data(),d.t.data(),d.p.size())){}
    ~Entry4(){g4::release(s);}
    size_t bytes(){return g4::bytes(s);}
    size_t get(const Query& q,uint32_t* out){return g4::search(s,q,out);}
};
void edgeChecks() {
    Data d;
    for(unsigned i=0;i<129;++i) {
        double a=(i%5)*1e-10;
        d.add({cos(a),sin(a),0,i==128?0u:UINT32_MAX-i},{{"a","a",i%3?"abc":"other"}});
    }
    Entry4 engine(d);
    for(Point c:vector<Point>{{1,0,0,0},{0,0,1,0},{-1,0,0,0}})
    for(string term:{"","a","ab","abc","other","missing"})
    for(double r:{0.,dist2(c,d.p[1]),2.,4.,double(INFINITY)}) {
        Query q{c,r,term};
        uint32_t out[10];
        size_t n=engine.get(q,out);
        if(n>10 || Answer4(out,out+n)!=d.scan(q)) throw runtime_error("edge mismatch");
    }
}
#endif
static Point origin4(mt19937_64& rng,int mode,uint32_t id){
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
struct Request { Query q; int kind; Answer4 expected; };
const char* labels[]={"nearest","radius","common","local","rare","absent","offroad"};
int main(int argc,char** argv) {
#ifndef CONTROL_ONLY
    edgeChecks();
#endif
    size_t n=stoull(argv[1]);
    mt19937_64 rng(stoull(argv[2]));
    string shape=argv[3];
    int mode=shape=="sphere"?0:shape=="urban"?1:shape=="roads"?2:-1;
    if(n<10 || n>UINT32_MAX || mode<0) throw runtime_error("invalid size or shape");
    vector<string> dict(4352);
    for(size_t i=0;i<dict.size();++i) dict[i]="place"+to_string(i);
    auto local=[&](Point x) {
        int zone=clamp(int((atan2(x.y,x.x)+M_PI)*256/(2*M_PI)),0,255);
        return zone;
    };
    Data d;
    d.p.reserve(n); d.t.reserve(n);
    for(size_t i=0;i<n;++i) {
        auto p=origin4(rng,mode,uint32_t(i*2654435761u));
        d.add(p,{{rng()%4?"shop":"cafe",dict[local(p)],dict[256+rng()%4096]}});
    }
    auto queryDict=dict;
    vector<Request> requests;
    int kinds=mode==2?7:6;
    for(int i=0;i<12000;++i) for(int k=0;k<kinds;++k) {
        Point p=origin4(rng,mode,0);
        if(k==6) {
            double lat=asin(p.z)+.00025,lon=atan2(p.y,p.x);
            p={cos(lat)*cos(lon),cos(lat)*sin(lon),sin(lat),0};
        }
        double r=pow(10.,-6.+(rng()%601)*.01);
        Query q{p,k==0||k==6?double(INFINITY):r*r,{}};
        if(k==2) q.term="cafe";
        if(k==3) q.term=queryDict[local(p)];
        if(k==4) q.term=queryDict[256+rng()%4096];
        if(k==5) q.term="unknown";
        requests.push_back({q,k,{}});
    }
    shuffle(requests.begin(),requests.end(),rng);
    // Establish answers before timing. Recheck disagreements and a sample by scan.
    {
        Reference truth(d,16);
        size_t checked[7]={};
        for(auto& req:requests) {
            uint32_t ids[10];
            size_t count=truth.get(req.q,ids);
            req.expected.assign(ids,ids+count);
            if(checked[req.kind]++ < (n<=100000?8:1) && req.expected!=d.scan(req.q))
                throw runtime_error("reference mismatch");
        }
    }
    cout<<"shape,n,seed,engine,query,build_ms,extra_bytes,p50_ns,p99_ns,count\n";
    auto trial=[&](string name,auto make) {
        auto start=Clock4::now();
        auto engine=make();
        double ms=chrono::duration<double,milli>(Clock4::now()-start).count();
        size_t mem=engine.bytes();
        vector<long long> times[7];
        int seen[7]={};
        for(auto& req:requests) {
            uint32_t ids[10];
            auto before=Clock4::now();
            size_t count=engine.get(req.q,ids);
            auto ns=chrono::duration_cast<chrono::nanoseconds>(Clock4::now()-before).count();
            if(count>10) throw runtime_error("invalid count");
            if(count!=req.expected.size() || !equal(ids,ids+count,req.expected.begin())) {
                auto exact=d.scan(req.q);
                if(Answer4(ids,ids+count)!=exact) throw runtime_error(name+" mismatch "+labels[req.kind]);
                req.expected=std::move(exact);
            }
            if(++seen[req.kind]>2000) times[req.kind].push_back(ns);
        }
        for(int k=0;k<kinds;++k) {
            auto& v=times[k]; sort(v.begin(),v.end());
            cout<<shape<<','<<n<<','<<argv[2]<<','<<name<<','<<labels[k]<<','<<ms<<','
                <<mem<<','<<v.at(4999)<<','<<v.at(9899)<<','<<v.size()<<endl;
        }
    };
    vector<int> order={8,16,32,64};
#ifndef CONTROL_ONLY
    order.push_back(0);
#endif
    shuffle(order.begin(),order.end(),rng);
    for(int leaf:order) {
#ifndef CONTROL_ONLY
        if(!leaf) {trial("entry",[&]{return Entry4(d);}); continue;}
#endif
        trial("nano"+to_string(leaf),[&]{return Reference(d,leaf);});
    }
}
