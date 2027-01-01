#pragma once
#include "../../earth/places.h"
#include <algorithm>
#include <bit>
#include <numeric>
#include <string>
#include <tuple>

namespace textgeo {
using namespace std;
using Point = earth::Spot;
using Words = vector<string>;
struct Row { Point p; Words words; };
struct Query { Point p; double limit; unsigned k; Words prefixes; };
using Hit = pair<double,unsigned>;
using Hits = vector<Hit>;
using Range = pair<unsigned,unsigned>;

inline double squared(Point a, Point b) {
    double x=a[0]-b[0], y=a[1]-b[1], z=a[2]-b[2];
    return x*x+y*y+z*z;
}
struct Top {
    const Query& q;
    Hits hits;
    double limit;
    int budget=-1; // negative for unrestricted search
    explicit Top(const Query& q): q(q), limit(q.limit) {}
    void add(double d, unsigned id) {
        Hit h{d,id};
        if (d>limit) return;
        if (hits.size()==q.k) {
            if (h>=hits.front()) return;
            pop_heap(hits.begin(),hits.end());
            hits.back()=h;
        } else hits.push_back(h);
        push_heap(hits.begin(),hits.end());
        if (hits.size()==q.k) limit=hits.front().first;
    }
};

enum Plan { Spatial, Postings, Integrated };
struct Item { Point p; unsigned row, begin, end; };
struct Node {
    Point lo,hi;
    unsigned begin,end,left=0,right=0;
    double bound(Point p) const {
        for (int i=0;i<3;i++) p[i]=clamp(p[i],lo[i],hi[i])-p[i];
        return squared(p,Point{0,0,0});
    }
};
struct List {
    Range key;
    unsigned offset,count;
};
constexpr unsigned threshold=256;
template<class T> size_t bytes(const vector<T>& a) { return a.capacity()*sizeof(T); }

class Index {
    Plan plan;
    vector<Item> items;
    vector<Node> nodes;
    vector<unsigned> ids, offsets;
    vector<char> dictionary;
    vector<List> lists;
    vector<unsigned> sparse;
    vector<uint64_t> dense;

    string_view word(unsigned i) const {
        return {dictionary.data()+offsets[i],offsets[i+1]-offsets[i]};
    }
    Range lookup(string_view prefix) const {
        unsigned a=0,b=offsets.size()-1;
        while (a<b) {
            unsigned mid=(a+b)/2;
            if (word(mid)<prefix) a=mid+1; else b=mid;
        }
        unsigned first=a;
        b=offsets.size()-1;
        while (a<b) {
            unsigned mid=(a+b)/2;
            if (word(mid).starts_with(prefix)) a=mid+1; else b=mid;
        }
        return {first,a};
    }
    // Split only on 64-row boundaries. Each leaf maps to one bitmap word.
    unsigned build(unsigned a,unsigned b) {
        Node n{items[a].p,items[a].p,a,b};
        for (unsigned j=a;j<b;j++) for (int i=0;i<3;i++) {
            n.lo[i]=min(n.lo[i],items[j].p[i]);
            n.hi[i]=max(n.hi[i],items[j].p[i]);
        }
        unsigned index=nodes.size();
        nodes.push_back(n);
        unsigned leaf=plan==Spatial ? 16 : 64;
        if (b-a>leaf) {
            int dim=0;
            for (int i=1;i<3;i++)
                if (n.hi[i]-n.lo[i]>n.hi[dim]-n.lo[dim]) dim=i;
            unsigned m=a+((b-a+leaf-1)/leaf/2)*leaf;
            nth_element(items.begin()+a,items.begin()+m,items.begin()+b,
                [dim](const Item& x,const Item& y){
                    return tie(x.p[dim],x.row)<tie(y.p[dim],y.row);
                });
            nodes[index].left=build(a,m);
            nodes[index].right=build(m,b);
        }
        return index;
    }
    // One list per distinct nonempty prefix interval. Unary paths share a list.
    void emit(Range r,const vector<vector<unsigned>>& byWord) {
        vector<unsigned> rows;
        for (unsigned j=r.first;j<r.second;j++)
            rows.insert(rows.end(),byWord[j].begin(),byWord[j].end());
        if (r.second-r.first>1) {
            sort(rows.begin(),rows.end());
            rows.erase(unique(rows.begin(),rows.end()),rows.end());
        }
        unsigned offset;
        if (rows.size()<threshold) {
            offset=sparse.size();
            sparse.insert(sparse.end(),rows.begin(),rows.end());
        } else {
            offset=dense.size();
            dense.resize(offset+(items.size()+63)/64);
            for (unsigned i:rows) dense[offset+i/64]|=uint64_t(1)<<(i%64);
        }
        lists.push_back({r,offset,unsigned(rows.size())});
    }
    void branch(unsigned a,unsigned b,size_t depth,const vector<vector<unsigned>>& byWord) {
        while (a<b) {
            auto w=word(a);
            if (w.size()==depth) { ++a; continue; }
            unsigned end=a+1;
            while (end<b && word(end)[depth]==w[depth]) ++end;
            // Skip intermediate UTF-8 bytes unless the interval ends here.
            size_t common=depth+1;
            auto last=word(end-1);
            while (common<w.size() && w[common]==last[common]) ++common;
            bool complete=false;
            for (size_t j=depth+1;j<=common;j++)
                if (j==w.size() || (uint8_t(w[j])&192)!=128) complete=true;
            if (complete) emit({a,end},byWord);
            if (end>a+1) branch(a,end,common,byWord);
            a=end;
        }
    }
    bool matches(const Item& item,const vector<Range>& filters) const {
        for (auto [lo,hi]:filters) {
            unsigned i=item.begin;
            while (i<item.end && ids[i]<lo) ++i;
            if (i==item.end || ids[i]>=hi) return false;
        }
        return true;
    }
    void block(unsigned j,const vector<unsigned>& masks,Top& top) const {
        uint64_t bits=dense[masks.front()+j];
        for (size_t i=1;i<masks.size() && bits;i++) bits&=dense[masks[i]+j];
        while (bits) {
            auto& item=items[j*64+countr_zero(bits)];
            top.add(squared(item.p,top.q.p),item.row);
            bits&=bits-1;
        }
    }
    void visit(unsigned index,const vector<Range>& filters,const vector<unsigned>& masks,Top& top) const {
        if (top.budget==0) return;
        auto& n=nodes[index];
        if (n.left) {
            unsigned a=n.left,b=n.right;
            double x=nodes[a].bound(top.q.p),y=nodes[b].bound(top.q.p);
            if (x>y) { swap(a,b); swap(x,y); }
            if (x<=top.limit) visit(a,filters,masks,top);
            if (y<=top.limit) visit(b,filters,masks,top);
        } else if (!masks.empty()) {
            block(n.begin/64,masks,top);
            if (top.budget>0 && --top.budget==0 && top.hits.size()==top.q.k)
                top.budget=-1;
        }
        else for (unsigned i=n.begin;i<n.end;i++) {
            auto& item=items[i];
            double d=squared(item.p,top.q.p);
            if (d<=top.limit && matches(item,filters)) top.add(d,item.row);
        }
    }
public:
    Index(const vector<Row>& rows,Plan plan): plan(plan) {
        vector<string_view> words;
        for (auto& r:rows) for (auto& w:r.words) words.push_back(w);
        sort(words.begin(),words.end());
        words.erase(unique(words.begin(),words.end()),words.end());
        for (auto w:words) {
            offsets.push_back(dictionary.size());
            dictionary.insert(dictionary.end(),w.begin(),w.end());
        }
        offsets.push_back(dictionary.size());
        items.reserve(rows.size());
        for (unsigned i=0;i<rows.size();i++) {
            unsigned start=ids.size();
            for (auto& w:rows[i].words)
                ids.push_back(lower_bound(words.begin(),words.end(),w)-words.begin());
            sort(ids.begin()+start,ids.end());
            ids.erase(unique(ids.begin()+start,ids.end()),ids.end());
            items.push_back({rows[i].p,i,start,unsigned(ids.size())});
        }
        if (plan!=Postings && !items.empty()) build(0,items.size());
        if (plan!=Spatial) {
            vector<vector<unsigned>> byWord(words.size());
            for (unsigned i=0;i<items.size();i++)
                for (unsigned j=items[i].begin;j<items[i].end;j++) byWord[ids[j]].push_back(i);
            branch(0,words.size(),0,byWord);
            sort(lists.begin(),lists.end(),[](auto& a,auto& b){return a.key<b.key;});
        }
        ids.shrink_to_fit(); dictionary.shrink_to_fit(); offsets.shrink_to_fit();
        lists.shrink_to_fit(); sparse.shrink_to_fit(); dense.shrink_to_fit(); nodes.shrink_to_fit();
    }
    size_t memory() const {
        return sizeof(*this)+bytes(items)+bytes(nodes)+bytes(ids)+bytes(offsets)+
               bytes(dictionary)+bytes(lists)+bytes(sparse)+bytes(dense);
    }
    Hits search(const Query& q,bool adaptive=false) const {
        if (!q.k || items.empty()) return {};
        Top top(q);
        vector<Range> filters;
        vector<unsigned> masks;
        const List* shortest=nullptr;
        for (auto& prefix:q.prefixes) {
            if (prefix.empty()) continue;
            Range r=lookup(prefix);
            if (r.first==r.second) return {};
            filters.push_back(r);
            if (plan==Spatial) continue;
            auto it=lower_bound(lists.begin(),lists.end(),r,[](auto& l,Range k){return l.key<k;});
            if (it==lists.end() || it->key!=r) throw logic_error("missing interval");
            if (!shortest || it->count<shortest->count) shortest=&*it;
            if (it->count>=threshold) masks.push_back(it->offset);
        }
        if (shortest && shortest->count<threshold) {
            for (unsigned j=0;j<shortest->count;j++) {
                auto& item=items[sparse[shortest->offset+j]];
                double d=squared(item.p,q.p);
                if (d<=top.limit && (filters.size()==1 || matches(item,filters))) top.add(d,item.row);
            }
        } else {
            if (plan!=Postings && nodes.front().bound(q.p)<=top.limit) {
                if (adaptive && masks.size()>1) top.budget=32;
                visit(0,filters,masks,top);
            }
            if (plan==Postings || top.budget==0) {
                // Restart from scratch so a visited row can never enter twice.
                top.hits.clear();
                top.limit=q.limit;
                if (masks.empty()) for (auto& item:items) top.add(squared(item.p,q.p),item.row);
                else for (unsigned j=0;j<(items.size()+63)/64;j++) block(j,masks,top);
            }
        }
        sort_heap(top.hits.begin(),top.hits.end());
        return top.hits;
    }
};
}
