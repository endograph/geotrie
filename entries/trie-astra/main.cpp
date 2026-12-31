#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
using namespace std;
using U = uint32_t;
using Key = uint64_t;
constexpr double rad = 3.14159265358979323846 / 180, R = 6371000;
constexpr int depth = 28;
struct Coord {
    double lat, lon;
    void normalize() {
        if (abs(lat)==90) lon=0;
        else if (lon==180) lon=-180;
    }
};
struct Point { Coord c; Key id; };

// Five rows and ten columns of 36 degrees. Children are ordered SW, SE, NW, NE.
Key spread(Key x) {
    x=(x | x<<16)&0x0000ffff0000ffffULL;
    x=(x | x<<8)&0x00ff00ff00ff00ffULL;
    x=(x | x<<4)&0x0f0f0f0f0f0f0f0fULL;
    x=(x | x<<2)&0x3333333333333333ULL;
    return (x | x<<1)&0x5555555555555555ULL;
}
Key key(Coord c) {
    constexpr Key side=1ULL<<depth;
    Key y=min(Key((c.lat+90)*(side/36.)), 5*side-1);
    Key x=min(Key((c.lon+180)*(side/36.)),10*side-1);
    Key root=(y>>depth)*10+(x>>depth);
    return root<<(2*depth) | spread(y%side)<<1 | spread(x%side);
}
string encode(Coord c,int error) {
    int d=error==3?20:error==100?15:9;
    Key v=key(c)>>(2*(depth-d));
    string s(d==20?7:d==15?6:4,'!');
    for(auto it=s.rbegin(); it!=s.rend(); ++it,v/=92) {
        int a=v%92+33;
        if(a>=34) ++a;
        if(a>=92) ++a;
        *it=char(a);
    }
    return s;
}
Coord decode(const string& s) {
    int d=s.size()==7?20:s.size()==6?15:9;
    Key v=0;
    for(char a:s) v=92*v+(a-33-(a>34)-(a>92));
    Key root=v>>(2*d);
    U x=root%10,y=root/10;
    for(int i=d-1;i>=0;--i) {
        x=x*2+((v>>(2*i))&1);
        y=y*2+((v>>(2*i+1))&1);
    }
    double step=36./(1<<d);
    return {(y+.5)*step-90,(x+.5)*step-180};
}

using Vec=array<double,3>;
Vec unit(Coord c) {
    double p=c.lat*rad,l=c.lon*rad;
    return {cos(p)*cos(l),cos(p)*sin(l),sin(p)};
}
struct Box {
    float lo[3]={2,2,2},hi[3]={-2,-2,-2};
    void add(Vec v) {
        for(int j=0;j<3;++j) {
            float f=v[j];
            lo[j]=min(lo[j],f); hi[j]=max(hi[j],f);
        }
    }
    void add(const Box& b) {
        for(int j=0;j<3;++j) {
            lo[j]=min(lo[j],b.lo[j]); hi[j]=max(hi[j],b.hi[j]);
        }
    }
    double bound(Vec v) const {
        double s=0;
        for(int j=0;j<3;++j) {
            double gap=max({lo[j]-v[j],v[j]-hi[j],0.});
            s+=gap*gap;
        }
        return s;
    }
};
constexpr U leaf=1u<<31;
struct Node { Box box; U first=0,n=0; };
struct Range { U first,n; };
struct Term { Key offset; Range roots; };
struct Header { Key magic,points,refs,nodes,terms,strings,nt; };
constexpr Key magic=0x4153545241000001ULL;
struct Row { Point p; Key path; string word; };
struct Builder {
    vector<Row> rows;
    vector<U> refs;
    vector<Node> nodes;
    vector<Term> terms;
    string words;
    Key path(U i,bool filtered) const { return rows[filtered?refs[i]:i].path; }

    // Consume the next differing digit, skipping unary chains.
    Range split(U a,U b,bool filtered,int shift) {
        U cuts[51]={a},n=0;
        while(a<b) {
            Key prefix=path(a++,filtered)>>shift;
            while(a<b && path(a,filtered)>>shift==prefix) ++a;
            cuts[++n]=a;
        }
        U first=nodes.size();
        nodes.resize(first+n);
        for(U i=0;i<n;++i) {
            U start=cuts[i],end=cuts[i+1];
            Node node;
            Key diff=path(start,filtered)^path(end-1,filtered);
            if(end-start<=16 || !diff) {
                node.first=start;
                node.n=leaf|(end-start);
                for(U j=start;j<end;++j)
                    node.box.add(unit(rows[filtered?refs[j]:j].p.c));
            } else {
                int bit=63-__builtin_clzll(diff);
                Range children=split(start,end,filtered,bit&~1);
                node.first=children.first;
                node.n=children.n;
                for(U j=0;j<children.n;++j) node.box.add(nodes[children.first+j].box);
            }
            nodes[first+i]=node;
        }
        return {first,n};
    }
    Range forest(U a,U b,bool filtered) {
        if(b-a<=32) return {a,leaf|(b-a)};
        return split(a,b,filtered,2*depth);
    }
    void build(const char* src,const char* dst) {
        ifstream in(src);
        if(!in) throw runtime_error("opening input");
        Row row;
        while(in>>row.p.id>>row.p.c.lat>>row.p.c.lon>>row.word) {
            row.p.c.normalize();
            row.path=key(row.p.c);
            rows.push_back(row);
        }
        if(!in.eof() || rows.size()>=leaf) throw runtime_error("invalid input or too many rows");
        sort(rows.begin(),rows.end(),[](const Row& a,const Row& b){return a.path<b.path;});
        U n=rows.size();
        terms.push_back({0,forest(0,n,false)});
        refs.resize(n);
        for(U i=0;i<n;++i) refs[i]=i;
        sort(refs.begin(),refs.end(),[&](U a,U b){
            int cmp=rows[a].word.compare(rows[b].word);
            return cmp?cmp<0:a<b;
        });
        for(U a=0;a<n;) {
            U end=a+1;
            const string& word=rows[refs[a]].word;
            while(end<n && rows[refs[end]].word==word) ++end;
            terms.push_back({words.size(),forest(a,end,true)});
            words+=word; words+='\0';
            a=end;
        }
        Header h{magic,sizeof(Header),0,0,0,0,terms.size()};
        h.refs=h.points+n*sizeof(Point);
        h.nodes=h.refs+((n+1ULL)&~1ULL)*sizeof(U);
        h.terms=h.nodes+nodes.size()*sizeof(Node);
        h.strings=h.terms+terms.size()*sizeof(Term);
        ofstream out(dst,ios::binary);
        out.exceptions(ios::badbit|ios::failbit);
        auto write=[&](const void* p,size_t bytes){if(bytes) out.write((const char*)p,bytes);};
        write(&h,sizeof h);
        for(const Row& r:rows) write(&r.p,sizeof(Point));
        if(n%2) refs.push_back(0);
        write(refs.data(),refs.size()*sizeof(U));
        write(nodes.data(),nodes.size()*sizeof(Node));
        write(terms.data(),terms.size()*sizeof(Term));
        write(words.data(),words.size());
        out.close();
    }
};

struct Index {
    const char* base;
    size_t bytes;
    const Point* points;
    const U* refs;
    const Node* nodes;
    const Term* terms;
    const char* words;
    size_t nt;
    explicit Index(const char* file) {
        int fd=open(file,O_RDONLY);
        struct stat st;
        if(fd<0 || fstat(fd,&st) || st.st_size<off_t(sizeof(Header))) throw runtime_error("opening index");
        bytes=st.st_size;
        base=(const char*)mmap(nullptr,bytes,PROT_READ,MAP_PRIVATE,fd,0);
        close(fd);
        if(base==MAP_FAILED) throw runtime_error("mapping index");
        auto& h=*(const Header*)base;
        if(h.magic!=magic || h.strings>bytes) throw runtime_error("bad index");
        points=(const Point*)(base+h.points);
        refs=(const U*)(base+h.refs);
        nodes=(const Node*)(base+h.nodes);
        terms=(const Term*)(base+h.terms);
        words=base+h.strings;
        nt=h.nt;
    }
    ~Index(){munmap((void*)base,bytes);}
    Range lookup(const string& word) const {
        if(word=="-") return terms[0].roots;
        auto it=lower_bound(terms+1,terms+nt,word,[&](const Term& t,const string& w){
            return strcmp(words+t.offset,w.c_str())<0;
        });
        return it!=terms+nt && word==words+it->offset ? it->roots : Range{};
    }
};

using Hit=pair<double,Key>;
struct Search {
    const Index& db;
    Coord q;
    Vec v;
    double p,cp,radius,limit;
    size_t k;
    bool filtered;
    vector<Hit> hits;
    void tighten(double meters) {
        if(meters<0 || meters>=R*3.141592653589793) { limit=5; return; }
        // Accommodate float box coordinates and rounding of the distance kernel.
        double chord=2*sin(meters/(2*R))+2e-7;
        limit=chord*chord;
    }
    double distance(Coord c) const {
        if(q.lat==c.lat && q.lon==c.lon) return 0;
        if(abs(q.lat)==90 || abs(c.lat)==90) return R*(abs(q.lat-c.lat)*rad);
        double d=c.lon-q.lon+180;
        if(d<0) d+=360;
        else if(d>=360) d-=360;
        double t=c.lat*rad;
        double a=sin((p-t)/2),b=sin(((d-180)*rad)/2);
        double h=pow(a,2.)+cp*cos(t)*pow(b,2.);
        return (2*R)*asin(sqrt(min(1.,h)));
    }
    void scan(U first,U count) {
        for(U i=first;i<first+count;++i) {
            const Point& pt=db.points[filtered?db.refs[i]:i];
            Hit h{distance(pt.c),pt.id};
            if(radius>=0 && h.first>radius) continue;
            if(k && hits.size()==k) {
                if(h>=hits.front()) continue;
                pop_heap(hits.begin(),hits.end());
                hits.pop_back();
            }
            hits.push_back(h);
            if(k) {
                push_heap(hits.begin(),hits.end());
                if(hits.size()==k) tighten(hits.front().first);
            }
        }
    }
    void visit(Range r) {
        if(r.n&leaf) return scan(r.first,r.n^leaf);
        pair<double,U> order[50];
        U n=0;
        for(U i=r.first;i<r.first+r.n;++i) {
            double d=db.nodes[i].box.bound(v);
            if(d<=limit) order[n++]={d,i};
        }
        if(k) sort(order,order+n);
        for(U i=0;i<n;++i) {
            if(order[i].first>limit) continue;
            auto& child=db.nodes[order[i].second];
            visit({child.first,child.n});
        }
    }
    void run() {
        string word;
        while(cin>>q.lat>>q.lon>>k>>radius>>word) {
            q.normalize();
            v=unit(q); p=q.lat*rad; cp=cos(p);
            filtered=word!="-";
            hits.clear();
            tighten(radius);
            visit(db.lookup(word));
            if(k) sort_heap(hits.begin(),hits.end());
            else sort(hits.begin(),hits.end());
            for(size_t i=0;i<hits.size();++i) {
                if(i) cout<<' ';
                cout<<hits[i].second;
            }
            cout<<'\n'<<flush;
        }
    }
    explicit Search(const Index& index):db(index){}
};

int main(int argc,char** argv) try {
    ios::sync_with_stdio(false);
    cin.tie(nullptr);
    cout.precision(17);
    string op=argc>1?argv[1]:"";
    if(op=="build" && argc==4) Builder{}.build(argv[2],argv[3]);
    else if(op=="query" && argc==3) {
        Index db(argv[2]);
        Search(db).run();
    } else if(op=="encode") {
        Coord c; int e;
        while(cin>>c.lat>>c.lon>>e) {
            c.normalize();
            cout<<encode(c,e)<<'\n'<<flush;
        }
    } else if(op=="decode") {
        string s;
        while(cin>>s) {
            Coord c=decode(s);
            cout<<c.lat<<'\t'<<c.lon<<'\n'<<flush;
        }
    } else return 2;
    return 0;
} catch(const exception& e) { cerr<<e.what()<<'\n'; return 1; }
