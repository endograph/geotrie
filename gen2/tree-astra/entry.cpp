#include "api.h"
#include <algorithm>
#include <arm_neon.h>
#include <cmath>
#include <vector>

namespace {
#ifndef LEAF
#define LEAF 16
#endif
struct Box {
    double lo[3]={2,2,2}, hi[3]={-2,-2,-2};
    void add(const Point& p) {
        double v[]={p.x,p.y,p.z};
        for(int j=0;j<3;++j) {
            lo[j]=std::min(lo[j],v[j]);
            hi[j]=std::max(hi[j],v[j]);
        }
    }
    int axis() const {
        int a=0;
        for(int j=1;j<3;++j) if(hi[j]-lo[j]>hi[a]-lo[a]) a=j;
        return a;
    }
};
// Pad by two representable steps so rounding the query cannot
// enlarge a small gap, even across a binade boundary.
float pad(double v,float dir) {
    return std::nextafterf(std::nextafterf(float(v),dir),dir);
}
struct alignas(128) Node {
    float lo[3][4], hi[3][4];
    int child[4];
};
struct alignas(64) Leaf {
    double x[LEAF],y[LEAF],z[LEAF];
    uint32_t id[LEAF];
    int n;
};
struct Hit {
    double d;
    uint32_t id;
    bool operator<(Hit b) const {return d<b.d || (d==b.d && id<b.id);}
};
struct Best {
    Hit a[10];
    Best(){for(auto& h:a) h={INFINITY,0};}
    inline void offer(Hit h) {
        if(!(h<a[0])) return;
        // Worst first. Each replacement shifts only the beaten prefix.
        int j=0;
        while(j<9 && h<a[j+1]) {a[j]=a[j+1];++j;}
        a[j]=h;
    }
    void finish(uint32_t* out) {
        for(int i=0;i<10;++i) out[i]=a[9-i].id;
    }
};
struct Tree {
    std::vector<Node> nodes;
    std::vector<Leaf> leaves;
    int root;
    static Box bounds(const Point* p,int n) {
        Box b;
        for(int i=0;i<n;++i)b.add(p[i]);
        return b;
    }
    static int cut(Point* p,int n,Box b) {
        int k=b.axis();
        auto coord=[k](Point a){return k==0?a.x:k==1?a.y:a.z;};
        int m=n/2;
#ifndef MEDIAN_ONLY
        double split=(b.lo[k]+b.hi[k])*0.5;
        m=std::partition(p,p+n,[&](Point a){return coord(a)<split;})-p;
        if(m>=std::max(2,n/5) && n-m>=std::max(2,n/5)) return m;
        m=n/2;
#endif
        std::nth_element(p,p+m,p+n,[&](Point a,Point b){return coord(a)<coord(b);});
        return m;
    }
    int make(Point* p,int n,Box b) {
        if(n<=LEAF) {
            Leaf& l=leaves.emplace_back();
            l.n=n;
            for(int i=0;i<n;++i) {
                l.x[i]=p[i].x;l.y[i]=p[i].y;l.z[i]=p[i].z;l.id[i]=p[i].id;
            }
            return -int(leaves.size());
        }
        int idx=nodes.size();
        nodes.emplace_back();
        int m=cut(p,n,b);
        for(int side=0;side<2;++side) {
            Point* r=p+side*m;
            int len=side?n-m:m;
            int half=cut(r,len,bounds(r,len));
            for(int t=0;t<2;++t) {
                int i=2*side+t;
                Point* s=r+t*half;
                int count=t?len-half:half;
                Box box=bounds(s,count);
                for(int j=0;j<3;++j) {
                    nodes[idx].lo[j][i]=pad(box.lo[j],-INFINITY);
                    nodes[idx].hi[j][i]=pad(box.hi[j],INFINITY);
                }
                int c=make(s,count,box);
                nodes[idx].child[i]=c;
            }
        }
        return idx;
    }
    Tree(const Point* p,size_t n) {
        std::vector<Point> work(p,p+n);
        leaves.reserve(n/6);
        nodes.reserve(n/18);
        root=make(work.data(),n,bounds(p,n));
        if(leaves.capacity()>n/6) leaves.shrink_to_fit();
        if(nodes.capacity()>n/18) nodes.shrink_to_fit();
    }
    struct Query {
        const Tree& tree;
        Point q;
        Best best;
        void scan(int idx) {
            const Leaf& l=tree.leaves[~idx];
            double d[LEAF];
            for(int i=0;i<LEAF;i+=2) {
                auto x=vsubq_f64(vld1q_f64(l.x+i),vdupq_n_f64(q.x));
                auto y=vsubq_f64(vld1q_f64(l.y+i),vdupq_n_f64(q.y));
                auto z=vsubq_f64(vld1q_f64(l.z+i),vdupq_n_f64(q.z));
                vst1q_f64(d+i,vaddq_f64(vaddq_f64(vmulq_f64(x,x),vmulq_f64(y,y)),vmulq_f64(z,z)));
            }
            for(int i=0;i<l.n;++i) if(d[i]<=best.a[0].d) best.offer({d[i],l.id[i]});
        }
        void visit(int idx) {
            if(idx<0) return scan(idx);
            const Node& node=tree.nodes[idx];
            auto gap=[&](int j,float x) {
                auto v=vdupq_n_f32(x);
                auto g=vmaxq_f32(vdupq_n_f32(0),vmaxq_f32(vsubq_f32(vld1q_f32(node.lo[j]),v),vsubq_f32(v,vld1q_f32(node.hi[j]))));
                return vmulq_f32(g,g);
            };
            auto sum=vaddq_f32(vaddq_f32(gap(0,q.x),gap(1,q.y)),gap(2,q.z));
            // Discount float rounding and flush tiny lower bounds to zero.
            auto bound=vmulq_n_f32(vmaxq_f32(vsubq_f32(sum,vdupq_n_f32(1e-36f)),vdupq_n_f32(0)),0.99999f);
            float d[4]; vst1q_f32(d,bound);
            // Visit the better pair first, closest child within each pair.
            int a=d[0]<=d[1]?0:1,b=d[2]<=d[3]?2:3;
            if(d[b]<d[a]) std::swap(a,b);
            int c=a^1,e=b^1;
            if(d[a]<=best.a[0].d) visit(node.child[a]);
            if(d[c]<=best.a[0].d) visit(node.child[c]);
            if(d[b]<=best.a[0].d) visit(node.child[b]);
            if(d[e]<=best.a[0].d) visit(node.child[e]);
        }
    };
};
}
extern "C" void* build(const Point* p,size_t n){return new Tree(p,n);}
extern "C" void nearest(void* index,const Point& q,uint32_t out[10]){
    auto& tree=*static_cast<Tree*>(index);
    Tree::Query query{tree,q,{}};
    query.visit(tree.root);
    query.best.finish(out);
}
extern "C" void destroy(void* index){delete static_cast<Tree*>(index);}
