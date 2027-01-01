#include "api.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#ifdef ASTRA_CHECK_ORDER
#include <cassert>
#endif
#include <memory>
#include <vector>

namespace curve {
namespace {
// Quadrants are numbered 2*x+y. Each byte holds four two-bit fields.
struct Node {
    uint32_t base;
    uint8_t mask, forward, inverse, flip;
    unsigned child(unsigned q) const {
        return base + std::popcount(unsigned(mask) & ((1u<<q)-1));
    }
};
unsigned field(unsigned map, unsigned i) { return map >> (2*i) & 3; }
uint64_t spread(uint64_t a) {
    a=(a|a<<16)&0x0000ffff0000ffffULL;
    a=(a|a<<8)&0x00ff00ff00ff00ffULL;
    a=(a|a<<4)&0x0f0f0f0f0f0f0f0fULL;
    a=(a|a<<2)&0x3333333333333333ULL;
    return (a|a<<1)&0x5555555555555555ULL;
}
uint32_t compact(uint64_t a) {
    a &= 0x5555555555555555ULL;
    a=(a|a>>1)&0x3333333333333333ULL;
    a=(a|a>>2)&0x0f0f0f0f0f0f0f0fULL;
    a=(a|a>>4)&0x00ff00ff00ff00ffULL;
    a=(a|a>>8)&0x0000ffff0000ffffULL;
    return uint32_t(a|a>>16);
}
uint64_t morton(XY p) { return spread(p.x)<<1 | spread(p.y); }
uint64_t low(unsigned n) { return n==64 ? ~0ULL : (1ULL<<n)-1; }
}
struct Model {
    // Top 12 input bits -> output prefix, reversal and one-based node.
    std::array<uint32_t,4096> jump{};
    size_t count;
    std::unique_ptr<Node[]> nodes;
};
size_t bytes(const Model* m) { return sizeof(Model)+sizeof(Node)*m->count; }
void release(Model* m) { delete m; }

uint64_t encode(const Model* m, XY p) {
    uint64_t z=morton(p);
    unsigned header=m->jump[z>>52];
    uint64_t key=uint64_t(header)<<52;
    unsigned rev=(header>>12&1)*3, shift=52, next=header>>13;
    while (next) {
        const Node a=m->nodes[next-1];
        shift-=2;
        unsigned q=(z>>shift)&3;
        key |= uint64_t(field(a.forward,q)^rev)<<shift;
        if (a.flip>>q&1) rev^=3;
        if (!(a.mask>>q&1)) break;
        next=a.child(q)+1;
    }
    return key | ((rev ? ~z : z) & low(shift));
}

namespace {
// Return the corresponding Morton bit string. For a half quadrant
// the next two inverse entries identify which axis remains free.
uint64_t unpack(const Model* m, uint64_t key, unsigned depth, uint64_t& freeBits) {
    unsigned rev=0, shift=64, i=0;
    uint64_t z=0;
    freeBits=low(64-depth);
    if (m->count) while (64-shift<depth) {
        Node a=m->nodes[i];
        shift-=2;
        unsigned d=((key>>shift)&3)^rev, q=field(a.inverse,d);
        z |= uint64_t(q)<<shift;
        if (63-shift==depth) {
            freeBits=low(shift)|(uint64_t(q^field(a.inverse,d^1))<<shift);
            return z;
        }
        if (a.flip>>q&1) rev^=3;
        if (!(a.mask>>q&1)) break;
        i=a.child(q);
    }
    return z | ((rev ? ~key : key)&low(shift));
}
XY split(uint64_t z) { return {compact(z>>1),compact(z)}; }

using Order=std::array<unsigned,4>;
unsigned swapXY(unsigned q) { return (q>>1)|((q&1)<<1); }
Order transform(Order order, unsigned reflection, bool transpose) {
    for (auto& q:order) q=(transpose?swapXY(q):q)^reflection;
    return order;
}
struct Branch {
    Node node{};
    std::array<size_t,4> sizes{};
    Order order{};
};
struct Record { uint64_t z; XY p; };

struct Compiler {
    std::vector<Branch> tree;
    std::vector<Record> data;
    std::vector<XY> row, scratch;
    double radius=0;

    void build(unsigned id,size_t start,size_t end,unsigned shift,unsigned mirror,bool transpose) {
        Branch b;
        b.order=transform({0,1,3,2},mirror,transpose);
        b.node.base=tree.size();
        for(size_t j=start;j<end;++j) ++b.sizes[data[j].z>>shift&3];
        for(unsigned q=0;q<4;++q) {
            size_t n=b.sizes[q];
            if(shift && n>8 && tree.size()<(1048576-sizeof(Model))/sizeof(Node)) {
                b.node.mask |= 1u<<q;
                tree.emplace_back();
            }
        }
        tree[id]=b;
        for(unsigned d=0;d<4;++d) {
            unsigned q=b.order[d];
            size_t l=start;
            for(unsigned k=0;k<q;++k) l+=b.sizes[k];
            size_t r=l+b.sizes[q];
            if(b.node.mask>>q&1)
                build(b.node.child(q),l,r,shift-2,mirror^(d==3?3:0),transpose^(d==0||d==3));
            else for(size_t j=l;j<r;++j) row.push_back(data[j].p);
        }
    }

    // Include one neighboring page on each side to price changes in
    // adjacency across the subtree boundary. Approximate disks by squares
    // for the run term. A perimeter penalty also handles tiny windows.
    double cost(size_t l,size_t r) const {
        double total=0;
        Box prev{};
        size_t begin=l/64*64;
        if(begin) begin-=64;
        for(size_t i=begin;i<std::min(row.size(),((r+63)/64+1)*64);i+=64) {
            Box a{row[i],row[i]};
            for(size_t j=i+1;j<std::min(i+64,row.size());++j) {
                XY p=row[j];
                a.lo.x=std::min(a.lo.x,p.x); a.hi.x=std::max(a.hi.x,p.x);
                a.lo.y=std::min(a.lo.y,p.y); a.hi.y=std::max(a.hi.y,p.y);
            }
            double w=a.hi.x-a.lo.x, h=a.hi.y-a.lo.y;
            double area=w*h+2*radius*(w+h);
            total+=std::sqrt(area)+0.32*(w+h);
            if(i!=begin) {
                auto common=[&](unsigned l1,unsigned l2,unsigned h1,unsigned h2){
                    return std::max(0.,2*radius+std::min(h1,h2)-std::max(l1,l2));
                };
                double overlap=common(a.lo.x,prev.lo.x,a.hi.x,prev.hi.x)*
                               common(a.lo.y,prev.lo.y,a.hi.y,prev.hi.y);
                total+=0.65*(area+4*radius*radius-overlap)/(w+h+2*radius+1);
            }
            prev=a;
        }
        return total;
    }
    void tune(unsigned id,size_t l,bool rev) {
        Branch& b=tree[id];
        size_t r=l;
        size_t pos[4];
        for(unsigned d=0;d<4;++d) {
            unsigned q=b.order[d^(rev?3:0)];
            pos[q]=r;
            if(b.node.mask>>q&1) tune(b.node.child(q),r,rev^(b.node.flip>>q&1));
            r+=b.sizes[q];
        }
        if(l/64==(r-1)/64) return;
        // Keep child spans in their current physical order. A changed flip
        // bit reverses that entire span, including any Morton suffixes.
        std::copy(row.begin()+l,row.begin()+r,scratch.begin()+l);
        auto apply=[&](Order order,unsigned flip){
            auto out=row.begin()+l;
            for(unsigned d=0;d<4;++d) {
                unsigned q=order[d^(rev?3:0)];
                auto first=scratch.begin()+pos[q],last=first+b.sizes[q];
                if((flip^b.node.flip)>>q&1) out=std::reverse_copy(first,last,out);
                else out=std::copy(first,last,out);
            }
        };
        Order best=b.order;
        unsigned flips=b.node.flip;
        double score=cost(l,r);
        auto trial=[&](Order order,unsigned flip) {
            apply(order,flip);
            double value=cost(l,r);
            if(value<score) { score=value; best=order; flips=flip; }
        };
        // The first pair must share a coordinate. Both pairs can be
        // independently traversed in either direction.
        for(unsigned first=0;first<4;++first) for(unsigned axis:{1u,2u})
            for(unsigned last:{first^3,first^axis^3})
                trial({first,first^axis,last^axis,last},b.node.flip);
        for(unsigned q=0;q<4;++q) if(b.sizes[q]>1) trial(best,flips^(1u<<q));
        apply(best,flips);
        b.order=best;
        b.node.flip=flips;
    }
};
}
XY decode(const Model* m,uint64_t key) {
    uint64_t unused;
    return split(unpack(m,key,64,unused));
}
Box bounds(const Model* m,uint64_t key,unsigned depth) {
    uint64_t mask;
    uint64_t z=unpack(m,key,depth,mask);
    return {split(z&~mask),split(z|mask)};
}
Model* compile(const XY* points,size_t n,const Window* windows,size_t count) {
    Compiler c;
    if(n>8) {
        c.data.reserve(n); c.row.reserve(n);
        for(size_t j=0;j<n;++j) c.data.push_back({morton(points[j]),points[j]});
        std::sort(c.data.begin(),c.data.end(),[](Record a,Record b){return a.z<b.z;});
        c.tree.resize(1);
        c.build(0,0,n,62,0,false);
        for(size_t j=0;j<count;++j) c.radius+=windows[j].radius;
        c.radius=count?c.radius/count:4294967296.*std::sqrt(64./n);
#ifndef ASTRA_UNTUNED
        c.scratch.resize(n);
        for(int pass=0;pass<2;++pass) c.tune(0,0,false);
#endif
    }
    auto m=std::make_unique<Model>();
    m->count=c.tree.size();
    m->nodes=std::make_unique<Node[]>(m->count);
    for(size_t i=0;i<m->count;++i) {
        Node a=c.tree[i].node;
        for(unsigned d=0;d<4;++d) {
            unsigned q=c.tree[i].order[d];
            a.forward|=d<<(2*q);
            a.inverse|=q<<(2*d);
        }
        m->nodes[i]=a;
    }
    for(unsigned top=0;top<m->jump.size();++top) {
        unsigned prefix=0, rev=0, next=m->count?1:0;
        for(int shift=10;shift>=0;shift-=2) {
            unsigned q=top>>shift&3, d=q;
            if(next) {
                Node a=m->nodes[next-1];
                d=field(a.forward,q);
                prefix|=(d^rev)<<shift;
                if(a.flip>>q&1) rev^=3;
                next=(a.mask>>q&1)?a.child(q)+1:0;
            } else prefix|=(q^rev)<<shift;
        }
        m->jump[top]=prefix | ((rev&1)<<12) | (next<<13);
    }
#ifdef ASTRA_CHECK_ORDER
    for(size_t i=1;i<c.row.size();++i)
        assert(encode(m.get(),c.row[i-1])<=encode(m.get(),c.row[i]));
#endif
    return m.release();
}
}
