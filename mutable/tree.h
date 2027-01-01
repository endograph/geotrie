#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>
#include <stdexcept>
#include <type_traits>

namespace moving {
// Local 0.1 m units. Coordinates in [0, 2^20), ID is a dense slot number.
constexpr int Side = 1 << 20;
struct Point { int x, y, id; };
inline int64_t square(int x) { return int64_t(x)*x; }
struct Top {
    Point q;
    int64_t limit;
    using Hit = std::pair<int64_t,int>;
    std::array<Hit,10> hits{};
    int n = 0;
    Top(Point p,int radius):q(p),limit(square(radius)) {}
    void add(Point p) {
        Hit v{square(p.x-q.x)+square(p.y-q.y), p.id};
        if (v.first>limit || (n==10 && v>=hits[9])) return;
        int j=std::min(n,9);
        while(j && v<hits[j-1]) {hits[j]=hits[j-1]; --j;}
        hits[j]=v;
        if (n<10) ++n;
        if (n==10) limit=hits[9].first;
    }
    bool operator==(const Top& b) const {
        return n==b.n && std::equal(hits.begin(),hits.begin()+n,b.hits.begin());
    }
};

template<bool Compact> class BasicTree {
    struct Node {
        std::unique_ptr<Node[]> children;
        std::vector<Point> rows;
        int count=0;
        uint32_t last=0; // Last live 64-row block, including overflow at unit cells.
    };
    struct Location { Node* node=nullptr; size_t pos=0; };
    using Slot=std::conditional_t<Compact,uint32_t,Location>;
    // Handle zero denotes absence. Recycle block IDs when leaves split or merge.
    struct Block { Node* node; uint32_t tag,previous; };
    std::vector<Block> blocks;
    uint32_t freeHead=0;
    Location locate(int id) const {
        if constexpr(!Compact) return slots[id];
        else {
            uint32_t code=slots[id];
            if(!code) return {};
            const Block& b=blocks[code>>6];
            // Non-unit cells store an odd mask. Unit cells store an even row base.
            return {b.node,((b.tag&1)?0:b.tag)+(code&63)};
        }
    }
    void popBlock(Node& a) {
        auto id=a.last;
        a.last=blocks[id].previous;
        blocks[id]={nullptr,0,freeHead};
        freeHead=id;
    }
    void clearBlocks(Node& a) {
        if constexpr(Compact) while(a.last) popBlock(a);
    }
    std::vector<Slot> slots;
    Node root;
    static int quadrant(Point p,int half) {
        return bool(p.x&half)+2*bool(p.y&half);
    }
    void append(Node& a,Point p,int side) {
        if constexpr(Compact) {
            uint32_t pos=uint32_t(a.rows.size());
            if((pos&63)==0) {
                Block b{&a,side>1?uint32_t(side-1):pos,a.last};
                if(freeHead) {
                    a.last=freeHead;
                    freeHead=blocks[a.last].previous;
                    blocks[a.last]=b;
                } else {
                    if(blocks.size()>=(1u<<26)) throw std::length_error("block ID limit");
                    a.last=uint32_t(blocks.size());
                    blocks.push_back(b);
                }
            }
            slots[p.id]=(a.last<<6)|(pos&63);
        } else slots[p.id]={&a,a.rows.size()};
        a.rows.push_back(p);
    }
    void insert(Node& a,Point p,int side) {
        ++a.count;
        if(!a.children && a.count>64 && side>1) {
            clearBlocks(a);
            a.children=std::make_unique<Node[]>(4);
            for(Point r:a.rows) insert(a.children[quadrant(r,side/2)],r,side/2);
            std::vector<Point>().swap(a.rows);
        }
        if(a.children) insert(a.children[quadrant(p,side/2)],p,side/2);
        else append(a,p,side);
    }
    void gather(Node& dst,Node& src,int side) {
        if(src.children) for(int i=0;i<4;++i) gather(dst,src.children[i],side);
        else {clearBlocks(src);for(Point p:src.rows) append(dst,p,side);}
    }
    void erase(Node& a,Point p,int side) {
        --a.count;
        if(a.children) {
            erase(a.children[quadrant(p,side/2)],p,side/2);
            if(a.count<=24) {
                for(int i=0;i<4;++i) gather(a,a.children[i],side);
                a.children.reset();
            }
        } else {
            auto j=locate(p.id).pos;
            a.rows[j]=a.rows.back();
            slots[a.rows[j].id]=slots[p.id];
            a.rows.pop_back();
            if constexpr(Compact) if(a.rows.size()%64==0) popBlock(a);
            slots[p.id]={};
        }
    }
    static void visit(const Node& a,int x,int y,int side,Top& t) {
        if(!a.children) {
            for(auto p:a.rows) t.add(p);
            return;
        }
        int h=side/2, first=quadrant(t.q,h);
        for(int j=0;j<4;++j) {
            int k=first^j;
            const Node& child=a.children[k];
            if(!child.count) continue;
            int u=x+(k&1)*h,v=y+(k>>1)*h;
            auto d=square(t.q.x-std::clamp(t.q.x,u,u+h-1))
                  +square(t.q.y-std::clamp(t.q.y,v,v+h-1));
            if(d<=t.limit) visit(child,u,v,h,t);
        }
    }
    static size_t allocated(const Node& a) {
        size_t total=a.rows.capacity()*sizeof(Point);
        if(a.children) for(int i=0;i<4;++i) total+=sizeof(Node)+allocated(a.children[i]);
        return total;
    }
public:
    explicit BasicTree(int capacity):slots(capacity) {
        if constexpr(Compact) blocks.push_back({});
    }
    BasicTree(const BasicTree&)=delete;
    BasicTree& operator=(const BasicTree&)=delete;
    void put(Point p) {
        Location s=locate(p.id);
        if(s.node) {
            Point prev=s.node->rows[s.pos];
            bool same;
            if constexpr(Compact) {
                // Aligned cells share all coordinate bits above the side mask.
                uint32_t tag=blocks[slots[p.id]>>6].tag;
                uint32_t mask=(tag&1)?tag:0;
                same=uint32_t((prev.x^p.x)|(prev.y^p.y))<=mask;
            } else {
                Node* a=&root;
                for(int h=Side/2;a->children;h/=2) a=&a->children[quadrant(p,h)];
                same=a==s.node;
            }
            if(same) {s.node->rows[s.pos]=p; return;}
            erase(root,prev,Side);
        }
        insert(root,p,Side);
    }
    void remove(int id) {
        Location s=locate(id);
        if(s.node) erase(root,s.node->rows[s.pos],Side);
    }
    void search(Top& t) const {visit(root,0,0,Side,t);}
    size_t bytes() const {return sizeof(*this)+blocks.capacity()*sizeof(Block)+slots.capacity()*sizeof(Slot)+allocated(root);}
};
#ifdef GT_COMPACT
using Tree=BasicTree<true>;
#else
using Tree=BasicTree<false>;
#endif
}
