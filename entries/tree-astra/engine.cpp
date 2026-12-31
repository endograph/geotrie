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
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
using namespace std;
using U = uint32_t;
using Wide = uint64_t;
constexpr double pi = 3.14159265358979323846, rad = pi/180, R = 6371000;
struct Point { double lat, lon; };
Point canonical(double lat, double lon) {
    return {lat, abs(lat)==90 ? 0 : lon==180 ? -180 : lon};
}
using Vec = array<double,3>;
Vec sphere(Point p) {
    double c = cos(p.lat*rad);
    return {c*cos(p.lon*rad), c*sin(p.lon*rad), sin(p.lat*rad)};
}
double square(double x) { return x*x; }
double meters(Point a, Point b, double ca) {
    if (abs(a.lat)==90 || abs(b.lat)==90) return R*(abs(a.lat-b.lat)*rad);
    double d = b.lon-a.lon+180;
    if (d<0) d+=360;
    if (d>=360) d-=360;
    double h = square(sin((a.lat*rad-b.lat*rad)/2))
             + ca*cos(b.lat*rad)*square(sin((d-180)*rad/2));
    return 2*R*asin(sqrt(min(1.,h)));
}

// Child ranges are implicit. Each full binary subtree with L leaves
// consumes 2L-1 consecutive boxes, including its own.
constexpr U block = 16;
U leaves(U n) { return n/block + (n%block!=0); }
U split(U n) { return leaves(n)/2*block; }
constexpr double scale = 2147483646.;
struct Box {
    int32_t lo[3], hi[3];
    double lower(const Vec& q) const {
        double s=0;
        for (int j=0;j<3;++j) s+=square(max({0., lo[j]-q[j], q[j]-hi[j]}));
        return s;
    }
};
struct Row { Point p; Vec xyz; U id, term; };
struct Term { U name, begin, end, root; };
struct Header { Wide magic; U count, terms, boxes, names, big, reserved; };
constexpr Wide version=0x31454552545341ULL;
struct Builder {
    vector<Row> rows;
    vector<Box> boxes;
    vector<Term> terms;
    vector<string> words, ids;
    vector<U> order;
    U partitionTree(U start, U n) {
        Vec low=rows[order[start]].xyz, high=low;
        for (U i=start+1;i<start+n;++i) {
            auto& v=rows[order[i]].xyz;
            for (int j=0;j<3;++j) {
                low[j]=min(low[j],v[j]); high[j]=max(high[j],v[j]);
            }
        }
        Box box;
        int axis=0;
        for (int j=0;j<3;++j) {
            box.lo[j]=floor(low[j]*scale); box.hi[j]=ceil(high[j]*scale);
            if (high[j]-low[j]>high[axis]-low[axis]) axis=j;
        }
        U root=boxes.size();
        boxes.push_back(box);
        if (n>block) {
            U m=split(n);
            auto it=order.begin()+start;
            nth_element(it,it+m,it+n,[&](U a,U b){
                return rows[a].xyz[axis]<rows[b].xyz[axis];
            });
            partitionTree(start,m); partitionTree(start+m,n-m);
        }
        return root;
    }
    void build(const char* src,const char* dest) {
        ifstream in(src);
        if (!in) throw runtime_error("cannot open input");
        string line;
        bool big=false;
        while (getline(in,line)) {
            if (!line.empty() && line.back()=='\r') line.pop_back();
            auto tab=line.find('\t');
            auto id=line.substr(0,tab);
            id.erase(0,id.find_first_not_of('0'));
            big |= id.size()>10 || (id.size()==10 && id>"4294967295");
            char* s=line.data()+tab+1;
            double lat=strtod(s,&s), lon=strtod(s,&s);
            auto p=canonical(lat,lon);
            U i=rows.size();
            rows.push_back({p,sphere(p),i,i});
            ids.push_back(std::move(id));
            words.emplace_back(s+1);
        }
        if (in.bad()) throw runtime_error("input read error");
        U n=rows.size();
        order.resize(n);
        iota(order.begin(),order.end(),0);
        if (big) {
            sort(order.begin(),order.end(),[&](U a,U b){
                return ids[a].size()==ids[b].size()?ids[a]<ids[b]:ids[a].size()<ids[b].size();
            });
            vector<string> sorted;
            for (U i:order) {
                rows[i].id=sorted.size();
                sorted.push_back(std::move(ids[i]));
            }
            ids.swap(sorted);
        } else {
            for (auto& row:rows) row.id=strtoul(ids[row.id].c_str(),nullptr,10);
            vector<string>().swap(ids);
        }
        if (n) partitionTree(0,n);
        ofstream out(dest,ios::binary);
        out.exceptions(ios::badbit|ios::failbit);
        auto put=[&](const auto& value){out.write((const char*)&value,sizeof(value));};
        Header h{version,n,0,0,0,big,0};
        put(h);
        vector<Row> packed;
        packed.reserve(n);
        for (U i:order) { put(rows[i].p); packed.push_back(rows[i]); }
        rows.swap(packed);
        vector<Row>().swap(packed);
        for (auto& row:rows) put(row.id);
        sort(order.begin(),order.end(),[&](U a,U b){
            return words[rows[a].term]<words[rows[b].term];
        });
        string names;
        for (U i=0;i<n;) {
            U end=i+1;
            auto& word=words[rows[order[i]].term];
            while (end<n && words[rows[order[end]].term]==word) ++end;
            terms.push_back({U(names.size()),i,end,partitionTree(i,end-i)});
            names+=word; names+='\0';
            i=end;
        }
        for (auto i:order) put(i);
        for (auto& box:boxes) put(box);
        for (auto& term:terms) put(term);
        for (auto& id:ids) { put(U(names.size())); names+=id; names+='\0'; }
        if (names.size()>UINT32_MAX) throw runtime_error("string pool too large");
        out.write(names.data(),names.size());
        h.terms=terms.size(); h.boxes=boxes.size(); h.names=names.size();
        out.seekp(0); put(h); out.close();
    }
};

struct Index {
    const Header* h;
    const Point* points;
    const U *ids,*links,*offsets;
    const Box* boxes;
    const Term* terms;
    const char* names;
    size_t bytes;
    explicit Index(const char* path) {
        int fd=open(path,O_RDONLY);
        struct stat st;
        if (fd<0 || fstat(fd,&st) || st.st_size<(off_t)sizeof(Header))
            throw runtime_error("cannot open index");
        bytes=st.st_size;
        h=(const Header*)mmap(nullptr,bytes,PROT_READ,MAP_PRIVATE,fd,0);
        close(fd);
        if (h==MAP_FAILED || h->magic!=version || bytes!=sizeof(Header)+
            Wide(h->count)*(24+4*h->big)+sizeof(Box)*h->boxes+sizeof(Term)*h->terms+h->names)
            throw runtime_error("invalid index");
        points=(const Point*)(h+1);
        ids=(const U*)(points+h->count);
        links=ids+h->count;
        boxes=(const Box*)(links+h->count);
        terms=(const Term*)(boxes+h->boxes);
        offsets=(const U*)(terms+h->terms);
        names=(const char*)(offsets+h->big*h->count);
    }
    ~Index(){munmap((void*)h,bytes);}
};
double limitSquared(double d) {
    if (d<0 || d>=pi*R) return numeric_limits<double>::infinity();
    // Compare in scaled chord space. Allow for trig and angle rounding.
    return (4*square(sin(d/(2*R)))+1e-13)*square(scale);
}
struct Search {
    const Index& db;
    Point p;
    Vec q;
    double ca,radius,limit;
    Wide k;
    bool filtered;
    using Hit=pair<double,U>;
    vector<Hit> hits;
    explicit Search(const Index& index): db(index) {}
    void visit(U root,U start,U n) {
        if (n>block) {
            U m=split(n), left=root+1, right=root+2*leaves(m);
            double a=db.boxes[left].lower(q), b=db.boxes[right].lower(q);
            if (a<=b) {
                if (a<=limit) visit(left,start,m);
                if (b<=limit) visit(right,start+m,n-m);
            } else {
                if (b<=limit) visit(right,start+m,n-m);
                if (a<=limit) visit(left,start,m);
            }
            return;
        }
        for (U i=start;i<start+n;++i) {
            U j=filtered?db.links[i]:i;
            double d=meters(p,db.points[j],ca);
            if (radius>=0 && d>radius) continue;
            Hit hit{d,db.ids[j]};
            if (!k) { hits.push_back(hit); continue; }
            if (hits.size()==k) {
                if (hit>=hits.front()) continue;
                pop_heap(hits.begin(),hits.end());
                hits.back()=hit;
            } else hits.push_back(hit);
            push_heap(hits.begin(),hits.end());
            if (hits.size()==k) limit=limitSquared(hits.front().first);
        }
    }
    void query(string& line) {
        hits.clear();
        char* s=line.data();
        double lat=strtod(s,&s), lon=strtod(s,&s);
        p=canonical(lat,lon);
        k=strtoull(s,&s,10); radius=strtod(s,&s);
        string_view token(s+1);
        filtered=token!="-";
        U root=0,start=0,n=db.h->count;
        if (!n) return;
        if (filtered) {
            auto end=db.terms+db.h->terms;
            auto t=lower_bound(db.terms,end,token,[&](Term a,string_view word){
                return string_view(db.names+a.name)<word;
            });
            if (t==end || token!=db.names+t->name) return;
            root=t->root; start=t->begin; n=t->end-start;
        }
        q=sphere(p);
        for (double& v:q) v*=scale;
        ca=cos(p.lat*rad);
        limit=limitSquared(radius);
        if (db.boxes[root].lower(q)<=limit) visit(root,start,n);
        sort(hits.begin(),hits.end());
        bool first=true;
        for (auto hit:hits) {
            if (!first) cout<<' ';
            first=false;
            if (db.h->big) cout<<db.names+db.offsets[hit.second];
            else cout<<hit.second;
        }
    }
};

// Omit four confusable characters. Length selects a grid, including
// a shorter spelling for the first ranks of the two coarser precisions.
constexpr string_view alphabet=R"abc(!"#$%&'()*+,-./123456789:;<=>?@ABCDEFGHJKLMNPQRSTUVWXYZ[\]^_`abcdefghijkmnopqrstuvwxyz{|}~)abc";
static_assert(alphabet.size()==90);
struct Grid {
    Wide ny,nx;
    int width;
    Grid(int e) {
        ny=ceil(pi*R/(1.4142*e)); nx=2*ny;
        width=e==3?7:e==100?6:4;
    }
    string encode(Point p) const {
        Wide y=min(ny-1,Wide((p.lat+90)/180*ny));
        Wide x=min(nx-1,Wide((p.lon+180)/360*nx));
        Wide row=y>=ny/2?2*(y-ny/2):2*(ny/2-y)-1;
        Wide value=row*nx+x;
        string result(width,alphabet.front());
        for (int i=width-1;i>=0;--i) {
            result[i]=alphabet[value%90]; value/=90;
        }
        if (width!=7 && result.front()==alphabet.front()) result.erase(0,1);
        return result;
    }
    Point decode(string_view code) const {
        Wide value=0;
        for (char c:code) {
            auto digit=alphabet.find(c);
            if (digit==string_view::npos) throw runtime_error("invalid digit");
            value=value*90+digit;
        }
        Wide row=value/nx,x=value%nx;
        if (row>=ny) throw runtime_error("invalid cell");
        Wide y=row%2?ny/2-1-row/2:ny/2+row/2;
        return {(y+.5)*180/ny-90,(x+.5)*360/nx-180};
    }
};
int main(int argc,char** argv) try {
    ios::sync_with_stdio(false); cin.tie(nullptr); cout.precision(17);
    string mode=argc>1?argv[1]:"",line;
    if (mode=="build" && argc==4) Builder().build(argv[2],argv[3]);
    else if (mode=="query" && argc==3) {
        Index index(argv[2]); Search search(index);
        while (getline(cin,line)) {
            if (!line.empty() && line.back()=='\r') line.pop_back();
            search.query(line); cout<<endl;
        }
    } else if (mode=="encode") {
        double a,b,e;
        while (cin>>a>>b>>e) cout<<Grid(int(e)).encode(canonical(a,b))<<endl;
    } else if (mode=="decode") {
        while (cin>>line) {
            if (line.size()<3 || line.size()>7) throw runtime_error("invalid length");
            auto p=Grid(line.size()<5?10000:line.size()<=6?100:3).decode(line);
            cout<<p.lat<<'\t'<<p.lon<<endl;
        }
    } else throw runtime_error("usage: run build POINTS INDEX | query INDEX | encode | decode");
    return 0;
} catch (const exception& e) { cerr<<e.what()<<'\n'; return 1; }
