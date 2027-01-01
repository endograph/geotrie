// Adversarial differential test against brute force.  test PART PARTS SEED
#include "entry.cpp"
#include <array>
#include <functional>
#include <iostream>
#include <random>
#include <string>
using namespace std;
using Answer = array<uint32_t,10>;
mt19937_64 rng;
double U(double a, double b) { return uniform_real_distribution<double>(a, b)(rng); }
Point ll(double lat, double lon) {
    double a = lat*M_PI/180, b = lon*M_PI/180; return {cos(a)*cos(b), cos(a)*sin(b), sin(a), 0};
}
Point any() { return ll(asin(U(-1,1))*180/M_PI, U(-180,180)); }
Point unit(double x, double y, double z) { double r = sqrt(x*x+y*y+z*z); return {x/r, y/r, z/r, 0}; }
Answer brute(const vector<Point>& p, const Point& q) {
    vector<pair<double,uint32_t>> h; for (auto& x : p) h.push_back({dist2(q,x), x.id});
    partial_sort(h.begin(), h.begin()+10, h.end()); Answer a; for (int i=0;i<10;i++) a[i]=h[i].second; return a;
}
double ulp(double x) { int k = int(rng()%5) - 2; while (k > 0) { x = nextafter(x, 9); k--; } while (k < 0) { x = nextafter(x, -9); k++; } return x; }
int main(int, char** v) {
    int part = atoi(v[1]), parts = atoi(v[2]); uint64_t seed = atoll(v[3]);
    vector<pair<string, function<void(vector<Point>&)>>> cases;
    for (int n : {10,11,24,25,26,33,64,200,1500}) cases.push_back({"uniform "+to_string(n), [=](auto& p){ for(int i=0;i<n;i++) p.push_back(any()); }});
    for (double w : {1e-2,1e-5,1e-8,1e-11,1e-14}) for (int n : {40,2000}) cases.push_back({"cluster "+to_string(log10(w))+" "+to_string(n), [=](auto& p){ Point c=any(); for(int i=0;i<n;i++) p.push_back(unit(c.x+U(-w,w),c.y+U(-w,w),c.z+U(-w,w))); for(int i=0;i<20;i++) p.push_back(any()); }});
    cases.push_back({"lattice 10 deg", [](auto& p){ for(int a=-90;a<=90;a+=10) for(int b=-180;b<=180;b+=10) p.push_back(ll(a,b)); }});
    cases.push_back({"lattice fine", [](auto& p){ for(int a=0;a<45;a++) for(int b=0;b<45;b++) p.push_back(ll(a*.001,179.98+b*.001)); }});
    cases.push_back({"all same", [](auto& p){ Point c=any(); for(int i=0;i<2000;i++) p.push_back(c); }});
    cases.push_back({"duplicates", [](auto& p){ for(int i=0;i<150;i++){ Point c=any(); int k=1+rng()%30; while(k--) p.push_back(c);} }});
    cases.push_back({"dense duplicates", [](auto& p){ for(int i=0;i<300;i++){ Point c=ll(U(10,10.01),U(20,20.01)); int k=1+rng()%12; while(k--) p.push_back(c);} }});
    cases.push_back({"pole fan", [](auto& p){ for(int i=0;i<1000;i++) p.push_back(ll(90,U(-180,180))); for(int i=0;i<1000;i++) p.push_back(ll(-90+fabs(U(0,1e-7)),U(-180,180))); }});
    cases.push_back({"ring", [](auto& p){ for(int i=0;i<2000;i++) p.push_back(ll(60,i*.18)); }});
    cases.push_back({"meridian", [](auto& p){ for(int i=0;i<2000;i++) p.push_back(ll(U(-90,90),180)); }});
    cases.push_back({"cube edges", [](auto& p){ for(int i=0;i<2000;i++){ double t=U(-1,1); int s=rng()%2?1:-1,u=rng()%2?1:-1; int k=rng()%3; p.push_back(k==0?unit(s,u,t):k==1?unit(s,t,u):unit(t,s,u)); } for(int i=0;i<8;i++) p.push_back(unit(i&1?1:-1,i&2?1:-1,i&4?1:-1)); }});
    cases.push_back({"dyadic cells", [](auto& p){ for(int a=-16;a<=16;a++) for(int b=-16;b<=16;b++) p.push_back(unit(a/16.,b/16.,1)); }});
    cases.push_back({"multiscale", [](auto& p){ Point c=any(); for(int i=0;i<2500;i++){ double w=pow(10,U(-16,0)); p.push_back(unit(c.x+w*U(-1,1),c.y+w*U(-1,1),c.z+w*U(-1,1))); } }});
    cases.push_back({"near ties", [](auto& p){ for(int i=0;i<200;i++){ Point c=any(); for(int j=0;j<12;j++) p.push_back({ulp(c.x),ulp(c.y),ulp(c.z),0}); } }});
    cases.push_back({"roads", [](auto& p){ for(int i=0;i<2500;i++) p.push_back(ll(int(rng()%5)+U(-1e-4,1e-4),U(170,190))); }});
    size_t asked = 0, wrong = 0, shown = 0;
    for (int round = 0; round < 3; round++) for (size_t c = 0; c < cases.size(); c++) {
        if (int((c + round) % parts) != part) continue;
        rng.seed(seed*1000003 + c*101 + round);
        vector<Point> p; cases[c].second(p);
        shuffle(p.begin(), p.end(), rng);
        uint32_t step = (uint32_t)rng() | 1, id = 0xffffffffu;     // unique, includes UINT32_MAX
        for (auto& x : p) { x.id = id; id += step; }
        if (find_if(p.begin(), p.end(), [](auto& x){ return x.id == 0; }) == p.end()) p.back().id = 0;
        vector<Point> q;
        for (int i = 0; i < 1500; i++) {
            Point a = p[rng()%p.size()], b = p[rng()%p.size()];
            switch (i % 8) {
                case 0: q.push_back(a); break;
                case 1: q.push_back({ulp(a.x), ulp(a.y), ulp(a.z), 0}); break;
                case 2: q.push_back(any()); break;
                case 3: q.push_back(dist2(a,b) < 3.9 ? unit(a.x+b.x, a.y+b.y, a.z+b.z) : a); break;
                case 4: { double w = pow(10, U(-12,-1)); q.push_back(unit(a.x+w*U(-1,1), a.y+w*U(-1,1), a.z+w*U(-1,1))); break; }
                case 5: q.push_back({-a.x, -a.y, -a.z, 0}); break;
                case 6: { double d = pow(2, int(rng()%12)); q.push_back(unit(1, int(U(-d,d))/d, int(U(-d,d))/d)); break; }
                case 7: { Point e[] = {{0,0,1,0},{0,0,-1,0},{1,0,0,0},{-1,0,0,0},{-1,-0.0,0,0},{0,1,0,0},{0,-1,0,0}}; q.push_back(i%16==7 ? e[rng()%7] : ll(double(int(rng()%19)*10-90), double(int(rng()%37)*10-180))); break; }
            }
        }
        void* s = build(p.data(), p.size());
        for (auto& x : q) {
            Answer a{}; nearest(s, x, a.data()); asked++;
            if (a != brute(p, x)) { wrong++; if (shown++ < 3) {
                cout << "WRONG " << cases[c].first << " round " << round << endl;
                auto line = [&](const Answer& r) { for (uint32_t id : r) for (auto& y : p) if (y.id == id) printf("  %u:%.17g", id, dist2(x, y)); puts(""); fflush(stdout); };
                line(a); line(brute(p, x));
            } }
        }
        destroy(s);
    }
    cout << "part " << part << ": " << asked << " queries, " << wrong << " wrong" << endl;
    return wrong != 0;
}
