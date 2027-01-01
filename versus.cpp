// versus DATA SEED file|curve   GeoTrie against nanoflann 2.1.1, S2 and GeoCell. One thread, engines take turns.
#include "geotrie.h"
#include "data.h"
#include <nanoflann.hpp>
#include "s2/s2cap.h"
#include "s2/s2cell_id.h"
#include "s2/s2closest_point_query.h"
#include "s2/s2latlng.h"
#include "s2/s2point_index.h"
#include "s2/s2region_coverer.h"
#pragma clang fp contract(off) // GeoCell's error bounds need this. The others keep the compiler's default.
#include "earth/places.h"
#pragma clang fp contract(on)
#include <functional>
#include <malloc/malloc.h>
#include <numeric>
#include <memory>
using namespace std; using geotrie::GeoTrie; using geotrie::Ids; typedef uint32_t u32;
typedef vector<u32> Out;
static vector<Place> P; static vector<array<double,3>> V; static vector<array<double,2>> L; static string set_, order_;
static const double R = 6371008.8;
static array<double,3> unit(double a, double o) { a *= M_PI/180; o *= M_PI/180; return {cos(a)*cos(o), cos(a)*sin(o), sin(a)}; }
static double d2(const array<double,3>& x, const array<double,3>& y) { double a=x[0]-y[0], b=x[1]-y[1], c=x[2]-y[2]; return a*a+b*b+c*c; }
static double chord2(double m) { double c = 2*sin(m/(2*R)); return c*c; }
template <class T, int D> struct Cloud { const vector<array<T,D>>& v; size_t kdtree_get_point_count() const { return v.size(); } T kdtree_get_pt(size_t i, size_t d) const { return v[i][d]; } template <class B> bool kdtree_get_bbox(B&) const { return false; } };
using C3 = Cloud<double,3>; using C2 = Cloud<double,2>;
using KD3 = nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double,C3>, C3, 3, u32>;
using KD2 = nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double,C2>, C2, 2, u32>;
using CF = Cloud<float,2>; using KF2 = nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<float,CF>, CF, 2, u32>;
using KDI = nanoflann::KDTreeSingleIndexIncrementalAdaptor<nanoflann::L2_Simple_Adaptor<double,C3>, C3, 3, u32>;
struct Q { double lat, lon, m; array<double,3> v; };
typedef function<void(const Q&, Out&)> Find;
struct Engine { string name, job; Find f; };
static size_t held() { malloc_statistics_t s; malloc_zone_statistics(nullptr, &s); return s.size_in_use; }
template <class F> auto built(const char* name, F f) { size_t a = held(); auto s = now(); auto t = f(); double b = since(s); printf("index,%s,%s,%s,%.1f,%.0f\n", set_.c_str(), order_.c_str(), name, double(held()-a)/double(P.size()), b*1e3); return t; }
static double mean(const Find& f, const vector<Q>& q) { Out o; double best = 1e18; for (int t=0;t<3;t++) { auto s=now(); for (auto& x:q) { o.clear(); f(x,o); } best=min(best,since(s)); } return best*1e9/double(q.size()); }
static double quantile(vector<float> v, double p) { sort(v.begin(), v.end()); return v[min(v.size()-1, size_t(p*double(v.size())))]; }

int main(int c, char** a) {
  if (c != 4) return 2; quiet(); P = load(a[1]); set_ = a[1]; if (auto i = set_.rfind('/'); i != set_.npos) set_ = set_.substr(i+1); order_ = a[3]; uint64_t seed = strtoull(a[2],0,10);
  mt19937_64 r(seed), other(seed+1000); bool world = set_.rfind("world",0)==0;
  if (order_ == "curve") sort(P.begin(), P.end(), [](auto& x, auto& y) { return geotrie::key(x.lat,x.lon) < geotrie::key(y.lat,y.lon); });
  size_t n = P.size(); V.reserve(n+200000); for (auto& x:P) V.push_back(unit(x.lat,x.lon)), L.push_back({x.lat,x.lon});
  auto make = [&](mt19937_64& g, double m, int k) { vector<Q> q; for (int i=0;i<k;i++) { Place x = P[g()%n]; q.push_back({x.lat,x.lon,m,unit(x.lat,x.lon)}); } return q; };
  vector<vector<Q>> tune; for (double m:{300.,2000.}) tune.push_back(make(other,m,200));
  auto score = [&](const Find& f) { double g=0; for (auto& q:tune) g += log(mean(f,q)); return g; };
  vector<Engine> es;
  // GeoTrie
  vector<double> la, lo; for (auto& x:P) la.push_back(x.lat), lo.push_back(x.lon);
  auto gt = built("GeoTrie", [&]{ return make_shared<GeoTrie>(la.data(), lo.data(), n); });
  auto rough = [gt](const Q& q, Out& o) { static Ids ids; ids.clear(); gt->find(geotrie::circle(q.lat,q.lon,q.m), ids); o.assign(ids.begin(), ids.end()); };
  static Ids raw; // the engine's own buffer, without the copy above, for timing
  Find fast = [gt](const Q& q, Out&) { raw.clear(); gt->find(geotrie::circle(q.lat,q.lon,q.m), raw); };
  auto exact = [gt](const Q& q, Out& o) { raw.clear(); gt->find(geotrie::circle(q.lat,q.lon,q.m), raw); double t=chord2(q.m); o.resize(raw.size()); size_t k=0; for (u32 i:raw) { o[k]=i; k += d2(V[i],q.v) < t; } o.resize(k); };
  es.push_back({"GeoTrie","box",fast}); es.push_back({"GeoTrie + distance check","circle",exact});
  double low=1e18, from=100;
  auto near = [gt](double from) { return [gt,from](const Q& q, Out& o) { static vector<pair<double,u32>> b; for (double m=from;;m*=2) { raw.clear(); gt->find(geotrie::circle(q.lat,q.lon,min(m,2.1e7)), raw); double t=m>2e7?9:chord2(m); b.clear(); if (raw.size()>=10) for (u32 i:raw) { double d=d2(V[i],q.v); if (d<t) b.push_back({d,i}); } if (b.size()>=10) { partial_sort(b.begin(), b.begin()+10, b.end()); for (int i=0;i<10;i++) o.push_back(b[i].second); return; } } }; };
  for (double f:{25.,50.,100.,200.,400.,800.}) if (double x=mean(near(f),tune[0]); x<low) low=x, from=f;
  printf("# nearest: GeoTrie starts at %g m\n", from); es.push_back({"GeoTrie + widening","nearest 10",near(from)});
  // nanoflann on unit vectors: exact anywhere on the globe
  static C3 c3{V}; static C2 c2{L}; size_t leaf=10; low=1e18;
  auto kd = [](shared_ptr<KD3> t) { return [t](const Q& q, Out& o) { static vector<nanoflann::ResultItem<u32,double>> res; res.clear(); nanoflann::SearchParameters p; p.sorted=false; (void)t->radiusSearch(q.v.data(), chord2(q.m), res, p); o.resize(res.size()); for (size_t i=0;i<res.size();i++) o[i]=res[i].first; }; };
  // ids only, no distances kept: nanoflann's leanest result set
  struct Just { using DistanceType = double; using IndexType = u32; u32* p; size_t k=0; double rr; Out& o; bool addPoint(double d, u32 i) { if (d<rr) o.push_back(i); return true; } double worstDist() const { return rr; } bool full() const { return true; } size_t size() const { return o.size(); } void init() {} void clear() {} void sort() {} bool empty() const { return o.empty(); } };
  auto lean = [](shared_ptr<KD3> t) { return [t](const Q& q, Out& o) { Just j{nullptr,0,chord2(q.m),o}; (void)t->findNeighbors(j, q.v.data()); }; };
  for (size_t f:{10,20,40,80}) { auto t=make_shared<KD3>(3,c3,nanoflann::KDTreeSingleIndexAdaptorParams(f)); if (double x=score(lean(t)); x<low) low=x, leaf=f; }
  printf("# nanoflann 3-D leaf %zu\n", leaf);
  auto k3 = built("nanoflann", [&]{ return make_shared<KD3>(3,c3,nanoflann::KDTreeSingleIndexAdaptorParams(leaf)); });
  es.push_back({"nanoflann","circle",lean(k3)}); es.push_back({"nanoflann, with distances","circle",kd(k3)});
  es.push_back({"nanoflann","nearest 10",[k3](const Q& q, Out& o) { double d[10]; o.resize(10); (void)k3->knnSearch(q.v.data(),10,o.data(),d); }});
  // GeoCell only answers the ten nearest
  auto cells = built("GeoCell", [&]{ return make_shared<earth::Places>(V.data(), n); });
  es.push_back({"GeoCell","nearest 10",[cells](const Q& q, Out& o) { o.resize(10); o.resize(cells->search(q.v, o.data())); }});
  if (!world) { // and its box query on plain latitude and longitude: the same job as GeoTrie::find
    auto boxf = [](shared_ptr<KD2> t) { return [t](const Q& q, Out& o) { auto A=geotrie::circle(q.lat,q.lon,q.m).part[0]; KD2::BoundingBox b; b[0].low=geotrie::latOf(geotrie::key(A.south,A.west)); b[0].high=geotrie::latOf(geotrie::key(A.north,A.east)); b[1].low=geotrie::lonOf(geotrie::key(A.south,A.west)); b[1].high=geotrie::lonOf(geotrie::key(A.north,A.east)); nanoflann::BoxResultSet<u32> s(o); (void)t->findWithinBox(s,b); }; };
    low=1e18; size_t l2=10; for (size_t f:{10,20,40,80}) { auto t=make_shared<KD2>(2,c2,nanoflann::KDTreeSingleIndexAdaptorParams(f)); if (double x=score(boxf(t)); x<low) low=x, l2=f; }
    printf("# nanoflann 2-D leaf %zu\n", l2); auto k2=make_shared<KD2>(2,c2,nanoflann::KDTreeSingleIndexAdaptorParams(l2)); es.push_back({"nanoflann","box",boxf(k2)}); }
  // and its best case: metres on a flat map in 32-bit floats. Right only for one city, and a little off at the rim.
  static vector<array<float,2>> F; static CF cf{F}; static double a0=0, o0=0, kx=0, ky=R*M_PI/180;
  if (!world) { for (auto& x:P) a0+=x.lat/double(n), o0+=x.lon/double(n); kx=ky*cos(a0*M_PI/180); for (auto& x:P) F.push_back({float((x.lon-o0)*kx),float((x.lat-a0)*ky)});
    struct JustF { using DistanceType=float; using IndexType=u32; float rr; Out& o; bool addPoint(float d, u32 i) { if (d<rr) o.push_back(i); return true; } float worstDist() const { return rr; } bool full() const { return true; } size_t size() const { return o.size(); } void sort() {} bool empty() const { return o.empty(); } };
    auto flat=[](shared_ptr<KF2> t) { return [t](const Q& q, Out& o) { float x[2]={float((q.lon-o0)*kx),float((q.lat-a0)*ky)}; JustF j{float(q.m*q.m),o}; (void)t->findNeighbors(j,x); }; };
    low=1e18; size_t l=10; for (size_t f:{10,20,40,80}) { auto t=make_shared<KF2>(2,cf,nanoflann::KDTreeSingleIndexAdaptorParams(f)); if (double x=score(flat(t)); x<low) low=x, l=f; }
    printf("# nanoflann flat leaf %zu\n", l); es.push_back({"nanoflann, flat map","flat circle",flat(make_shared<KF2>(2,cf,nanoflann::KDTreeSingleIndexAdaptorParams(l)))}); }
  // S2, as its own point index
  vector<S2Point> sp; for (auto& v:V) sp.push_back(S2Point(v[0],v[1],v[2]));
  auto si = built("S2PointIndex", [&]{ auto t=make_shared<S2PointIndex<int>>(); for (size_t i=0;i<n;i++) t->Add(sp[i],int(i)); return t; });
  auto s2r = make_shared<S2ClosestPointQuery<int>>(si.get()); auto s2n = make_shared<S2ClosestPointQuery<int>>(si.get()); s2n->mutable_options()->set_max_results(10);
  auto s2find = [si](shared_ptr<S2ClosestPointQuery<int>> q, bool radius) { return [si,q,radius](const Q& x, Out& o) { static vector<S2ClosestPointQuery<int>::Result> res; S2ClosestPointQuery<int>::PointTarget t(S2Point(x.v[0],x.v[1],x.v[2])); if (radius) q->mutable_options()->set_max_distance(S1ChordAngle::FromLength2(chord2(x.m))); q->FindClosestPoints(&t,&res); o.resize(res.size()); for (size_t i=0;i<res.size();i++) o[i]=u32(res[i].data()); }; };
  es.push_back({"S2PointIndex","circle",s2find(s2r,true)}); es.push_back({"S2PointIndex","nearest 10",s2find(s2n,false)});
  // S2, as cell ids in a sorted array: cover the circle with cells, look each one up
  struct Cells { vector<uint64_t> k; vector<u32> id; };
  auto sc = built("S2 cells, sorted", [&]{ auto t=make_shared<Cells>(); vector<pair<uint64_t,u32>> v; for (size_t i=0;i<n;i++) v.push_back({S2CellId(sp[i]).id(),u32(i)}); sort(v.begin(),v.end()); t->k.reserve(n); t->id.reserve(n); for (auto& x:v) t->k.push_back(x.first), t->id.push_back(x.second); return t; });
  auto cover = [sc](int cells, bool quick, bool check) { return [sc,cells,quick,check](const Q& q, Out& o) {
    static vector<S2CellId> cs; S2RegionCoverer::Options op; op.set_max_cells(cells); S2RegionCoverer rc(op); double t=chord2(q.m); S2Cap cap(S2Point(q.v[0],q.v[1],q.v[2]), S1ChordAngle::FromLength2(t*(1+1e-9)));
    if (quick) rc.GetFastCovering(cap,&cs); else rc.GetCovering(cap,&cs);
    auto at=sc->k.begin(); for (S2CellId x:cs) { auto b=lower_bound(at,sc->k.end(),x.range_min().id()), e=upper_bound(b,sc->k.end(),x.range_max().id()); at=e; const u32* p=&sc->id[0]+(b-sc->k.begin()); size_t m=size_t(e-b), was=o.size(); o.resize(was+m);
      if (!check) memcpy(o.data()+was,p,m*4); else { u32* d=o.data()+was; for (size_t i=0;i<m;i++) { *d=p[i]; d += d2(V[p[i]],q.v)<t; } o.resize(size_t(d-o.data())); } } }; };
  for (bool check:{true,false}) { low=1e18; int bc=8; bool bq=false; for (int x:{4,8,16,32}) for (bool q:{false,true}) { if (q && x!=8) continue; if (double s=score(cover(x,q,check)); s<low) low=s, bc=x, bq=q; } printf("# S2 cover check=%d cells %d quick %d\n", check, bc, bq);
    es.push_back({check?"S2 cells + distance check":"S2 cells", check?"circle":"box", cover(bc,bq,check)}); }

  for (double m:{50.,200.,500.,2000.,10000.}) { int k = m>=1e4?60:m>=2000?400:1000; auto q=make(r,m,k); size_t wrong=0;
    vector<Out> want(min(k,60)), ten(want.size()); for (size_t i=0;i<want.size();i++) { double t=chord2(m); vector<pair<double,u32>> d; for (size_t j=0;j<n;j++) { double x=d2(V[j],q[i].v); if (x<t) want[i].push_back(u32(j)); if (m==50) d.push_back({x,u32(j)}); } if (m==50) { partial_sort(d.begin(),d.begin()+10,d.end()); for (int j=0;j<10;j++) ten[i].push_back(d[j].second); } }
    vector<vector<float>> t(es.size(), vector<float>(q.size(),1e30f)); vector<double> total(es.size(),1e18); Out o; string load=load_average();
    for (int pass=0;pass<5;pass++) for (size_t e=0;e<es.size();e++) { if (es[e].job=="nearest 10" && m!=50) continue; for (size_t i=0;i<q.size();i++) { o.clear(); auto s=now(); es[e].f(q[i],o); t[e][i]=min(t[e][i],float(since(s)*1e9)); } auto s=now(); for (auto& x:q) { o.clear(); es[e].f(x,o); } total[e]=min(total[e],since(s)); }
    for (size_t e=0;e<es.size();e++) { auto& E=es[e]; bool nn=E.job=="nearest 10"; if (nn && m!=50) continue; size_t got=0, here=0;
      for (size_t i=0;i<want.size();i++) { o.clear(); if (E.name=="GeoTrie") rough(q[i],o); else E.f(q[i],o); got+=o.size(); here+=want[i].size();
        if (nn) { for (int j=0;j<10;j++) wrong += d2(V[o[j]],q[i].v)!=d2(V[ten[i][j]],q[i].v); continue; }
        sort(o.begin(),o.end()); if (adjacent_find(o.begin(),o.end())!=o.end()) wrong++; if (E.job=="flat circle") continue; if (E.job=="circle" ? o!=want[i] : !includes(o.begin(),o.end(),want[i].begin(),want[i].end())) wrong++; }
      printf("find,%s,%s,%llu,%s,%s,%g,%.0f,%.0f,%.0f,%.0f,%.3f,%zu,%s\n", set_.c_str(), order_.c_str(), (unsigned long long)seed, E.job.c_str(), E.name.c_str(), nn?0.:m, quantile(t[e],.5), quantile(t[e],.99), total[e]*1e9/double(q.size()), double(here)/double(want.size()), double(got)/double(max<size_t>(here,1)), wrong, load.c_str()); wrong=0; }
    fflush(stdout); }
  // Changes
  const size_t M=100000; auto u=[&]{ return double(r()>>11)*0x1p-53; }; vector<Place> in; for (size_t i=0;i<M;i++) { Place x=P[r()%n]; in.push_back({clamp(x.lat+(u()-.5)*.004,-90.,90.),clamp(x.lon+(u()-.5)*.004,-180.,180.)}); V.push_back(unit(in[i].lat,in[i].lon)); }
  vector<S2Point> ip; for (size_t i=0;i<M;i++) ip.push_back(S2Point(V[n+i][0],V[n+i][1],V[n+i][2]));
  auto timed=[&](const char* name, const char* what, auto f, size_t M=100000) { vector<float> v(M); auto t=now(); for (size_t i=0;i<M;i++) { auto s=now(); f(i); v[i]=float(since(s)*1e9); } printf("change,%s,%s,%llu,%s,%s,%.0f,%.0f,%.0f,%.0f\n", set_.c_str(), order_.c_str(), (unsigned long long)seed, name, what, since(t)*1e9/double(M), quantile(v,.5), quantile(v,.99), quantile(v,1)); };
  timed("GeoTrie","add",[&](size_t i){ gt->add(in[i].lat,in[i].lon,u32(n+i)); }); timed("GeoTrie","remove",[&](size_t i){ gt->remove(in[i].lat,in[i].lon,u32(n+i)); });
  timed("S2PointIndex","add",[&](size_t i){ si->Add(ip[i],int(n+i)); }); timed("S2PointIndex","remove",[&](size_t i){ si->Remove(ip[i],int(n+i)); });
  auto ki=built("nanoflann incremental",[&]{ auto t=make_shared<KDI>(3,c3); t->addPoints(0,u32(n-1)); return t; });
  auto q=make(r,500,400); Find inc=[ki](const Q& q, Out& o) { Just j{nullptr,0,chord2(q.m),o}; (void)ki->findNeighbors(j,q.v.data()); };
  printf("search500,%s,%s,%llu,nanoflann incremental %.0f,nanoflann %.0f,GeoTrie + check %.0f\n", set_.c_str(), order_.c_str(), (unsigned long long)seed, mean(inc,q), mean(lean(k3),q), mean(exact,q));
  timed("nanoflann incremental","add",[&](size_t i){ ki->addPoint(u32(n+i)); }); timed("nanoflann incremental","remove",[&](size_t i){ ki->removePoint(u32(n+i)); }, 5000);
}
