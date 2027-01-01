#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>
using namespace std;
using U = uint32_t;
constexpr int R = 1<<20;
constexpr U FULL = 1u<<31;

struct Box {
    int x=-R, y=-R, z=-R, t=-R, X=R, Y=R, Z=R, T=R;
    bool overlaps(const Box& q) const {
        return X>=q.x && x<=q.X && Y>=q.y && y<=q.Y &&
               Z>=q.z && z<=q.Z && T>=q.t && t<=q.T;
    }
    void extend(const Box& b) {
        x=min(x,b.x); y=min(y,b.y); z=min(z,b.z); t=min(t,b.t);
        X=max(X,b.X); Y=max(Y,b.Y); Z=max(Z,b.Z); T=max(T,b.T);
    }
};
struct Vertex { int x,y,t; };
struct Object { Box b; U id, start, count; int kind; };
struct Node { Box bounds; U begin, end, escape; };
vector<Vertex> vertices;
vector<Object> objects;
vector<Node> nodes;
vector<U> postings;

// Clip a common segment parameter against all relevant closed slabs.
struct Fraction {
    int64_t n,d;
    bool operator<(Fraction b) const { return n*b.d < b.n*d; }
};
bool segment(Vertex a, Vertex b, const Box& q, bool timed=false) {
    Fraction lo{0,1}, hi{1,1};
    auto clip = [&](int p,int r,int l,int h) {
        if (p==r) return l<=p && p<=h;
        if (p<r) {
            lo=max(lo,Fraction{l-p,r-p}); hi=min(hi,Fraction{h-p,r-p});
        } else {
            lo=max(lo,Fraction{p-h,p-r}); hi=min(hi,Fraction{p-l,p-r});
        }
        return !(hi<lo);
    };
    return (!timed || clip(a.t,b.t,q.t,q.T)) &&
           clip(a.x,b.x,q.x,q.X) && clip(a.y,b.y,q.y,q.Y);
}

enum Relation { Outside, Boundary, Interior };
// Requires overlap with the object's bounds. Interior certifies all XY
// in q for a polygon. Other hits only certify a nonempty intersection.
Relation classify(const Object& o,const Box& q) {
    if (o.kind=='P' || o.kind=='V' || o.count==1) return Boundary;
    const Vertex* v=vertices.data()+o.start;
    if (o.kind!='G') {
        bool timed=o.kind=='T';
        U i=1;
        if (timed && q.t>v[0].t)
            i=lower_bound(v+1,v+o.count,q.t,[](Vertex a,int t){return a.t<t;})-v;
        for (;i<o.count && (!timed || v[i-1].t<=q.T);++i)
            if (segment(v[i-1],v[i],q,timed)) return Boundary;
        return Outside;
    }
    bool inside=false;
    Vertex a=v[o.count-1];
    for (U i=0;i<o.count;++i) {
        Vertex b=v[i];
        if (segment(a,b,q)) return Boundary;
        if ((a.y>q.y)!=(b.y>q.y)) {
            int64_t cross=int64_t(b.x-a.x)*(q.y-a.y)-int64_t(b.y-a.y)*(q.x-a.x);
            if ((cross>0)==(b.y>a.y)) inside=!inside;
        }
        a=b;
    }
    return inside ? Interior : Outside;
}

void parse(istream& in) {
    char k;
    while (in>>k) {
        Object o{};
        o.kind=k;
        in>>o.id;
        auto& b=o.b;
        if (k=='V') in>>b.x>>b.y>>b.z>>b.X>>b.Y>>b.Z;
        else {
            if (k=='P') o.count=1;
            else if (k=='G'||k=='L'||k=='T') in>>o.count;
            else throw runtime_error("unknown geometry");
            if (!o.count) throw runtime_error("empty geometry");
            o.start=vertices.size();
            b.x=b.y=R; b.X=b.Y=-R; b.z=b.Z=0;
            for (U i=0;i<o.count;++i) {
                Vertex a{};
                in>>a.x>>a.y;
                if (k=='T') in>>a.t;
                b.x=min(b.x,a.x); b.X=max(b.X,a.x);
                b.y=min(b.y,a.y); b.Y=max(b.Y,a.y);
                vertices.push_back(a);
            }
            if (k=='T') {b.t=vertices[o.start].t; b.T=vertices.back().t;}
        }
        if (!in) throw runtime_error("incomplete geometry");
        objects.push_back(o);
    }
}

// Implicit Morton prefixes in preorder. A child owns the split plane
// alone when the whole object's projection lies on its side.
void build(Box cell,const vector<U>& ids) {
    U pos=nodes.size();
    Node n{objects[ids.front() & ~FULL].b,U(postings.size()),0,0};
    nodes.emplace_back();
    int side=cell.X-cell.x, mx=cell.x+side/2, my=cell.y+side/2;
    array<vector<U>,4> children;
    array<Box,4> tiles;
    for (int j=0;j<4;++j)
        tiles[j]={j&1?mx:cell.x,j&2?my:cell.y,-R,-R,j&1?cell.X:mx,j&2?cell.Y:my,R,R};
    for (U ref:ids) {
        const Object& o=objects[ref & ~FULL];
        auto& b=o.b;
        n.bounds.extend(b);
        int span=max(b.X-b.x,b.Y-b.y);
        if ((ref&FULL) || ids.size()<=12 || side<=1 || span>=(o.kind=='V'?4:8)*side) {
            postings.push_back(ref);
            continue;
        }
        int left=b.x>=mx, right=b.X>mx || left;
        int bottom=b.y>=my, top=b.Y>my || bottom;
        for (int y=bottom;y<=top;++y) for (int x=left;x<=right;++x) {
            int j=y*2+x;
            Relation r=classify(o,tiles[j]);
            if (r!=Outside) children[j].push_back(ref | (r==Interior ? FULL : 0));
        }
    }
    n.bounds.x=max(n.bounds.x,cell.x); n.bounds.y=max(n.bounds.y,cell.y);
    n.bounds.X=min(n.bounds.X,cell.X); n.bounds.Y=min(n.bounds.Y,cell.Y);
    n.end=postings.size();
    for (int j=0;j<4;++j) if (!children[j].empty()) build(tiles[j],children[j]);
    nodes[pos]=n;
    nodes[pos].escape=nodes.size();
}

template<class Stream,class T> void transfer(Stream& f,vector<T>& v) {
    uint64_t count=v.size();
    if constexpr (is_same_v<Stream,ofstream>) {
        f.write(reinterpret_cast<char*>(&count),sizeof count);
        if (count) f.write(reinterpret_cast<char*>(v.data()),sizeof(T)*count);
    } else {
        f.read(reinterpret_cast<char*>(&count),sizeof count);
        if (count>numeric_limits<U>::max()) throw runtime_error("invalid size");
        v.resize(count);
        if (count) f.read(reinterpret_cast<char*>(v.data()),sizeof(T)*count);
    }
}
template<class Stream> void persist(Stream& f) {
    f.exceptions(ios::failbit|ios::badbit);
    string magic="RASTRA01";
    if constexpr (is_same_v<Stream,ofstream>) f.write(magic.data(),8);
    else {
        f.read(magic.data(),8);
        if (magic!="RASTRA01") throw runtime_error("wrong index format");
    }
    transfer(f,objects); transfer(f,vertices); transfer(f,nodes); transfer(f,postings);
    f.close();
}

void queries(bool scan) {
    vector<U> seen(objects.size()),hits;
    U epoch=0;
    Box q;
    char k;
    while (cin>>k>>q.x>>q.y>>q.z>>q.t>>q.X>>q.Y>>q.Z>>q.T) {
        hits.clear();
        if (!++epoch) {fill(seen.begin(),seen.end(),0); ++epoch;}
        if (scan) {
            for (auto& o:objects)
                if (o.b.overlaps(q) && classify(o,q)!=Outside) hits.push_back(o.id);
        } else {
            for (U i=0;i<nodes.size();) {
                auto& n=nodes[i];
                if (!n.bounds.overlaps(q)) {i=n.escape; continue;}
                for (U j=n.begin;j<n.end;++j) {
                    U ref=postings[j], index=ref & ~FULL;
                    if (seen[index]==epoch) continue;
                    seen[index]=epoch;
                    const Object& o=objects[index];
                    if (o.b.overlaps(q) && ((ref&FULL) || classify(o,q)!=Outside))
                        hits.push_back(o.id);
                }
                ++i;
            }
        }
        sort(hits.begin(),hits.end());
        for (size_t i=0;i<hits.size();++i) {
            if (i) cout<<' ';
            cout<<hits[i];
        }
        cout<<endl;
    }
}
int main(int argc,char** argv) try {
    ios::sync_with_stdio(false); cin.tie(nullptr);
    if (argc==4 && string(argv[1])=="build") {
        ifstream in(argv[2]);
        if (!in) throw runtime_error("input unavailable");
        parse(in);
        vector<U> ids(objects.size());
        iota(ids.begin(),ids.end(),0u);
        if (!ids.empty()) build({},ids);
        ofstream out(argv[3],ios::binary);
        persist(out);
        cerr<<objects.size()<<" objects, "<<nodes.size()<<" nodes, "<<postings.size()
            <<" postings, "<<count_if(postings.begin(),postings.end(),[](U p){return p&FULL;})
            <<" interior\n";
    } else if (argc==3 && (string(argv[1])=="query" || string(argv[1])=="scan")) {
        ifstream in(argv[2],ios::binary);
        persist(in);
        queries(string(argv[1])=="scan");
    } else throw runtime_error("expected build INPUT INDEX or query INDEX");
} catch (const exception& e) {
    cerr<<e.what()<<'\n';
    return 1;
}
