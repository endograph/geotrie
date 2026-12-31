#include "api.h"
#include "nanoflann.hpp"
struct Cloud {
    const Point* p;
    size_t n;
    size_t kdtree_get_point_count() const { return n; }
    double kdtree_get_pt(size_t i,size_t d) const {
        return d==0?p[i].x:d==1?p[i].y:p[i].z;
    }
    template<class T> bool kdtree_get_bbox(T&) const { return false; }
};
using Tree=nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double,Cloud>,Cloud,3>;
struct Control {
    Cloud c;
    Tree tree;
    Control(const Point* p,size_t n,int leaf):c{p,n},tree(3,c,nanoflann::KDTreeSingleIndexAdaptorParams(leaf)){}
};
void* control(const Point* p,size_t n,int leaf){return new Control(p,n,leaf);}
void release(void* state){delete static_cast<Control*>(state);}
void lookup(void* state,const Point& q,uint32_t* out){
    auto& s=*static_cast<Control*>(state);
    double x[]={q.x,q.y,q.z},d[10];
    uint32_t ix[10];
    s.tree.knnSearch(x,10,ix,d);
    for(int i=0;i<10;++i) out[i]=s.c.p[ix[i]].id;
}
