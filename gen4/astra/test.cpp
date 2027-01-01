#include "../../arena/gen4/api.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace g4;
using namespace std;
using Hit=pair<double,uint32_t>;
static mt19937_64 rng(73011);
double rnd(){return generate_canonical<double,53>(rng);}
Point polar(double lat,double lon) {
    return {cos(lat)*cos(lon),cos(lat)*sin(lon),sin(lat),0};
}
Point randomPoint(){return polar(asin(2*rnd()-1),6.283185307179586*rnd());}
Point road(double lat,double lon,int rotation) {
    Point p=polar(lat,lon);
    if(rotation&1) p.x=-p.x;
    for(int j=0;j<rotation/2;j++) {
        swap(p.x,p.y); swap(p.y,p.z);
    }
    return p;
}
int main(){
    size_t calls=0;
    for(int mode=0;mode<12;mode++) {
        size_t n=mode==0?10:mode==1?25:mode>=6?6203:1751;
        double span=mode>=9?.004:.5;
        vector<Point> p(n);
        vector<Tags> tags(n);
        vector<string> unique(n);
        for(size_t i=0;i<n;i++){
            auto v=randomPoint();
            if(mode==2) v=polar(0,(i%8)*M_PI/4);
            if(mode==3) v=polar((rnd()-.5)*1e-10,M_PI/4+(rnd()-.5)*1e-10);
            if(mode==4 && i%5==0) v={0,0,1,0};
            if(mode>=6) v=road((int(i%3)-1)*.025+(rnd()-.5)*.00002,span*(rnd()-.5),mode-6);
            v.id=UINT32_MAX-uint32_t(i)*3141592653u;
            if(i==1) v.id=0;
            p[i]=v;
            unique[i]="single"+to_string(i);
            tags[i]={{"all",i%5?"common":"all",i%9==0?"common":v.z<0?"south":Token(unique[i])}};
        }
        void* idx=create(p.data(),tags.data(),n);
        for(int j=0;j<650;j++) {
            auto z=rng()%n;
            Point q=j%3==0?p[z]:randomPoint();
            if(mode>=6 && j%3) q=road((int(rng()%3)-1)*.025+(rnd()-.5)*(j%2?.001:.03),
                                        1.12*span*(rnd()-.5),mode-6);
            if(j%19==0) q={0,0,1,0};
            if(j%23==0) q=polar(0,M_PI/4);
            q.id=rng();
            string term;
            switch(j%10){
                case 0:term=unique[z];break;
                case 1:term="comm";break;
                case 2:term="south";break;
                case 3:case 4:term="common";break;
                case 5:term="all";break;
            }
            vector<Hit> expected;
            for(size_t i=0;i<n;i++){
                auto t=tags[i].words;
                if(term.empty() || find(t,t+3,term)!=t+3) expected.emplace_back(dist2(q,p[i]),p[i].id);
            }
            size_t keep=min<size_t>(10,expected.size());
            partial_sort(expected.begin(),expected.begin()+keep,expected.end());
            expected.resize(keep);
            double r=expected.empty()?0.:expected[rng()%expected.size()].first;
            for(double limit:{0.,1.e-28,r,nextafter(r,0.),nextafter(r,INFINITY),4.,double(INFINITY)}) {
                uint32_t out[10];
                size_t got=search(idx,{q,limit,term},out);
                size_t want=0;
                while(want<expected.size() && expected[want].first<=limit) ++want;
                if(got!=want || !equal(expected.begin(),expected.begin()+want,out,
                                       [](auto h,uint32_t id){return h.second==id;})){
                    fprintf(stderr,"mode %d query %d term %s radius %.17g got %zu wanted %zu\n",
                            mode,j,term.c_str(),limit,got,want);
                    return 1;
                }
                ++calls;
            }
        }
        release(idx);
    }
    printf("%zu exhaustive comparisons passed\n",calls);
}
