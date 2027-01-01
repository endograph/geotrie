#include <arm_neon.h>
#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <queue>
#include <random>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
static std::vector<std::vector<unsigned>> leaves;
#define CORE_READ(count_) ::leaves.emplace_back(&l.id[0], &l.id[0]+(count_))
#include "../../earth/places.h"
using namespace earth;
constexpr int LW=8192,LH=4096,N=1000000;
int main(int c, char** v) {
    std::vector<u8> light(size_t(LW) * LH); FILE* f = fopen(v[1], "rb"); if (!f || fread(light.data(), 1, light.size(), f) != light.size()) return puts("lights?"), 1; fclose(f);
    std::vector<double> sum(light.size()); double s = 0;
    for (int y = 0; y < LH; y++) { double area = std::cos((.5 - (y + .5) / LH) * M_PI); for (int x = 0; x < LW; x++) { double l = light[size_t(y) * LW + x] / 255.; l = l < .03 || y > LH * .86 || y < LH * .06 ? 0 : std::pow(l, .75); sum[size_t(y) * LW + x] = s += l * area; } }
    std::mt19937_64 r(81073); auto uni = [&] { return double(r() >> 11) * 0x1p-53; }; std::vector<Spot> p(N);
    for (auto& x : p) { size_t i = size_t(std::lower_bound(sum.begin(), sum.end(), uni() * s) - sum.begin()); double lon = ((double(i % LW) + uni()) / LW - .5) * 360, lat = (.5 - (double(i / LW) + uni()) / LH) * 180; x = spot(lat, lon); }
 // Uniform sample of the seeded data for the wide shot.
 FILE* sample=fopen("media/overview.tmp","wb");
 if(!sample) return 3;
 for(size_t i=0;i<N;i+=40){
   float xyz[3]={float(p[i][0]),float(p[i][1]),float(p[i][2])};
   if(fwrite(xyz,sizeof xyz,1,sample)!=1)return 3;
 }
 if(fclose(sample)||rename("media/overview.tmp","media/overview.bin"))return 3;
 sum.clear(); sum.shrink_to_fit();
 Plan plan; plan.work=120;
 Places index(p.data(),N,nullptr,nullptr,plan);
 double lat,lon;
 while(scanf("%lf%lf",&lat,&lon)==2){
   auto q=spot(lat,lon);
   unsigned ids[10], expected[10];
   unsigned atlas[10]; index.search(q,atlas);
   leaves.clear();
   index.tree.search(q,ids);
   core::Top top;
   for(unsigned i=0;i<N;i++) top.add({core::dist2<3>(p[i],q),i});
   for(int i=0;i<10;i++) expected[i]=top.h[i].id;
   if(memcmp(ids,expected,sizeof ids)||memcmp(atlas,expected,sizeof atlas)) return 2;
   auto rows = [&](const auto& ids){
     putchar('[');
     bool first=true;
     for(unsigned id:ids){
       const auto& a=p.at(id);
       printf("%s[%u,%.17g,%.17g,%.17g]",first?"":",",id,a[0],a[1],a[2]);
       first=false;
     }
     putchar(']');
   };
   size_t count=0;
   printf("{\"leaves\":[");
   for(const auto& leaf:leaves){
     if(count) putchar(',');
     rows(leaf);
     count+=leaf.size();
   }
   printf("],\"read\":%zu,\"hits\":",count);
   rows(ids);
   printf(",\"atlas\":");
   std::vector<unsigned> candidates;
   auto line=index.all.find(locate(q.data()));
   if(line!=none){
     const auto* record=index.all.lines+size_t(line)*lineBytes;
     unsigned slots=Atlas::linesOf(Atlas::head(record))*perLine;
     for(unsigned i=0;i<slots;i++){
       unsigned id;
       memcpy(&id,record+Atlas::idAt((i/perLine<<4)|(i%perLine)),4);
       if(id<N) candidates.push_back(id);
     }
   }
   rows(candidates);
   puts("}"); fflush(stdout);
 }
}
