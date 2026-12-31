#include "entry.cpp"
#include <random>
#include <cstdio>
#include <chrono>
#include <array>
int main(){
    std::mt19937_64 g(991);
    auto u=[&]{return std::generate_canonical<double,53>(g);};
    for(int mode=0;mode<5;++mode){
        int n=mode==4?1000000:4097;
        auto sample=[&](unsigned id){
            double a=asin(2*u()-1),b=u()*6.283185307179586;
            if(mode==1) a=(u()-.5)*1e-10,b=M_PI+(u()-.5)*1e-9;
            if(mode==2) a=M_PI/2-(u()-.5)*1e-14;
            if(mode==3) a=0,b=(g()%30)*1e-23;
            return Point{cos(a)*cos(b),cos(a)*sin(b),sin(a),id};
        };
        std::vector<Point> p;
        for(int i=0;i<n;++i) p.push_back(sample(i*23456561u));
        auto start=std::chrono::steady_clock::now();
        Tree* t=(Tree*)build(p.data(),n);
        auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        printf("mode %d n %d build %.2f ms extra %.2f B/point\n",mode,n,ms,
            double(t->nodes.capacity()*sizeof(Node)+t->leaves.capacity()*sizeof(Leaf)+sizeof(Tree))/n);
        for(int j=0;j<(mode==4?32:1000);++j){
            Point q=j%2?sample(0):p[g()%n];
            uint32_t out[10];nearest(t,q,out);
            std::array<std::pair<double,uint32_t>,10> best;
            best.fill({INFINITY,0});
            for(auto& r:p){
                auto h=std::pair{dist2(r,q),r.id};
                if(h<best.back()){
                    int k=9;
                    while(k && h<best[k-1]){best[k]=best[k-1];--k;}
                    best[k]=h;
                }
            }
            for(int k=0;k<10;++k) if(out[k]!=best[k].second) return 1;
        }
        destroy(t);
    }
    puts("4032 exact checks passed");
}
