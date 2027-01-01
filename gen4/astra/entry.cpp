#include "../../arena/gen4/api.h"
#include <algorithm>
#include <arm_neon.h>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <vector>
#define RW_NO_WARM
#include "../../gen3/point-opus/rows.h"
#include "../../gen3/point-opus/build.h"

namespace g4 {
namespace {
using std::vector;
using u32=uint32_t;
template<class T> size_t allocated(const vector<T>& v){return v.capacity()*sizeof(T);}
float down(double v){return std::nextafter(float(v),-INFINITY);}
float up(double v){return std::nextafter(float(v),INFINITY);}
#include "strip.h"
#include "radius.h"

// Child pairs occupy 64 contiguous bytes. Zero count denotes an internal node.
// Leaves index a permutation, in the global tree or a term-specific tree.
struct Node {
    float lo[3],hi[3];
    u32 offset,count;
    double lower(const Point& p) const {
        auto delta=[&](int i,double x){return std::max({0.,lo[i]-x,x-hi[i]});};
        double x=delta(0,p.x),y=delta(1,p.y),z=delta(2,p.z);
        return (x*x+y*y)+z*z;
    }
};
struct Group {
    u32 hash,token,offset,count,strip=0;
};
struct Engine {
    const Point* points;
    const Tags* tags;
    vector<Node> nodes;
    vector<u32> order;
    vector<Group> groups;
    vector<u32> directory;
    std::unique_ptr<rows::Index> atlas;
    u32 npoints;
    Strips strips;
    vector<Strips> filtered;
    size_t filterBytes=0;
    static constexpr u32 leaf=24;
    static u32 hash(Token t){return u32(std::hash<Token>{}(t));}
    Token word(u32 i) const {return tags[i/3].words[i%3];}
    size_t bytes() const {
        return sizeof(*this)+allocated(nodes)+allocated(order)+allocated(groups)+
               allocated(directory)+allocated(filtered)+filterBytes+strips.bytes()+(atlas?atlas->bytes():0);
    }
    void grow(u32 at,u32 begin,u32 end) {
        double low[]={2,2,2},high[]={-2,-2,-2};
        for(u32 j=begin;j<end;j++){
            auto& p=points[order[j]];
            for(int a=0;a<3;a++) {
                double v=Strips::coord(p,a);
                low[a]=std::min(low[a],v);
                high[a]=std::max(high[a],v);
            }
        }
        int axis=0;
        Node& node=nodes[at];
        for(int a=0;a<3;a++){
            node.lo[a]=down(low[a]); node.hi[a]=up(high[a]);
            if(high[a]-low[a]>high[axis]-low[axis]) axis=a;
        }
        if(end-begin<=leaf){node.offset=begin; node.count=end-begin; return;}
        double cut=(low[axis]+high[axis])*.5;
        auto key=[&](u32 i){return Strips::coord(points[i],axis);};
        auto first=order.begin()+begin,last=order.begin()+end;
        auto mid=std::partition(first,last,[&](u32 i){return key(i)<cut;});
        if(std::min(mid-first,last-mid)*12<last-first) {
            mid=first+(last-first)/2;
            std::nth_element(first,mid,last,[&](u32 i,u32 j){return key(i)<key(j);});
        }
        u32 right=mid-order.begin(),child=nodes.size();
        node.offset=child; node.count=0;
        nodes.resize(child+2);
        grow(child,begin,right); grow(child+1,right,end);
    }
    Engine(const Point* p,const Tags* t,size_t n):points(p),tags(t),npoints(n) {
        if(n>UINT32_MAX/4) throw std::length_error("32-bit posting offsets");
        struct Occurrence {u32 hash,token;};
        vector<Occurrence> postings;
        postings.reserve(3*n);
        for(u32 i=0;i<n;i++) {
            auto w=t[i].words;
            for(u32 j=0;j<3;j++) if(std::find(w,w+j,w[j])==w+j)
                postings.push_back({hash(w[j]),3*i+j});
        }
        std::sort(postings.begin(),postings.end(),[&](auto a,auto b){
            if(a.hash!=b.hash) return a.hash<b.hash;
            return word(a.token)<word(b.token);
        });
        order.reserve(n+postings.size());
        order.resize(n);
        std::iota(order.begin(),order.end(),0u);
        nodes.resize(1);
        grow(0,0,n);
        for(u32 i=0,j;i<postings.size();i=j) {
            auto [h,code]=postings[i];
            u32 begin=order.size();
            for(j=i;j<postings.size() && postings[j].hash==h && word(postings[j].token)==word(code);j++)
                order.push_back(postings[j].token/3);
            Group g{h,code,begin,j-i};
            if(g.count>leaf && g.count<n) {
                g.offset=nodes.size();
                nodes.emplace_back();
                grow(g.offset,begin,begin+g.count);
            }
            groups.push_back(g);
        }
        vector<Occurrence>().swap(postings);
        groups.shrink_to_fit(); nodes.shrink_to_fit();
        u32 bins=1;
        while(bins<groups.size() && bins<(1u<<19)) bins*=2;
        directory.resize(bins+1);
        for(u32 i=0,j=0;i<=bins;i++) {
            while(j<groups.size() && (uint64_t(groups[j].hash)*bins>>32)<i) ++j;
            directory[i]=j;
        }
#ifndef ASTRA_TREE_ONLY
        if(strips.make(points,n)) {
#ifndef ASTRA_GLOBAL_ONLY
            // Reuse the same window plan on large postings when affordable.
            // The tree remains available at strip ends, overlaps and ties.
            vector<Point> subset;
            size_t first=n;
            for(auto& g:groups) {
                size_t begin=first;
                first+=g.count;
                if(g.count<4096 || g.count==n || bytes()+size_t(31)*g.count>128*n) continue;
                subset.clear();
                for(size_t i=begin;i<first;i++) subset.push_back(points[order[i]]);
                Strips plan;
                if(plan.make(subset.data(),g.count) && bytes()+plan.bytes()+2*sizeof(Strips)<=128*n){
                    filterBytes+=plan.bytes();
                    filtered.push_back(std::move(plan));
                    g.strip=filtered.size();
                }
            }
#endif
            return;
        }
        if(n>=512){
            // Keep the complete exact backend even if compressed offsets overflow.
            try {atlas.reset(rows::make(points,n));}
            catch(const std::length_error&) {}
            if(bytes()>128*n) atlas.reset();
        }
#endif
    }
    struct State {
        Point center;
        double limit;
        rows::Top best;
        size_t emit(u32* out) const {
            for(int i=0;i<best.n;i++) out[i]=best.h[i].id;
            return best.n;
        }
    };
    void scan(State& s,u32 first,u32 count) const {
        for(u32 i=first;i<first+count;i++){
            const auto& p=points[order[i]];
            double d=dist2(p,s.center);
            if(d<=s.limit) {
                s.best.add({d,p.id});
                if(s.best.n==10) s.limit=s.best.worst();
            }
        }
    }
    void visit(State& s,const Node& node) const {
        if(node.count) return scan(s,node.offset,node.count);
        const Node* pair=nodes.data()+node.offset;
        double a=pair[0].lower(s.center),b=pair[1].lower(s.center);
        bool flip=b<a;
        if(std::min(a,b)<=s.limit) visit(s,pair[flip]);
        if(std::max(a,b)<=s.limit) visit(s,pair[!flip]);
    }
    size_t search(const Query& q,u32* out) const {
        State s{q.center,q.radius2,{}};
        u32 root=0;
        if(!q.term.empty()){
            u32 h=hash(q.term), bin=uint64_t(h)*(directory.size()-1)>>32;
            u32 j=directory[bin],end=directory[bin+1];
            while(j<end && (groups[j].hash!=h || word(groups[j].token)!=q.term)) ++j;
            if(j==end) return 0;
            auto& g=groups[j];
            if(g.count<=leaf) {scan(s,g.offset,g.count);return s.emit(out);}
            if(g.strip) {
                size_t count;
                if(filtered[g.strip-1].search(q,out,count)) return count;
            }
            if(g.count!=npoints) root=g.offset;
        }
        if(!root) {
            size_t count;
            if(!strips.route.empty() && strips.search(q,out,count)) return count;
            if(atlas) {
                if(q.radius2>=5.) {atlas->query(q.center,out); return 10;}
                if(bounded(*atlas,q,out,count)) return count;
            }
        }
        if(nodes[root].lower(s.center)<=s.limit) visit(s,nodes[root]);
        return s.emit(out);
    }
};
}
void* create(const Point* p,const Tags* t,size_t n) {
    return new Engine(p,t,n);
}
size_t search(void* index,const Query& q,uint32_t out[10]){
    return static_cast<const Engine*>(index)->search(q,out);
}
size_t bytes(void* index){return static_cast<const Engine*>(index)->bytes();}
void release(void* index){delete static_cast<Engine*>(index);}
}
