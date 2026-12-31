#include <algorithm>
#include <array>
#include <cmath>
#include <charconv>
#include <stdexcept>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <map>
#include <queue>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
using namespace std;
using U = uint64_t;
using I = uint32_t;
using Vec = array<double,3>;
constexpr double R=6371000, rad=3.14159265358979323846/180;
struct Geo {
    double lat,lon;
    void normalize() {
        if(abs(lat)==90) lon=0;
        if(lon==180) lon=-180;
    }
    Vec xyz() const {
        double p=lat*rad, l=lon*rad;
        return {cos(p)*cos(l),cos(p)*sin(l),sin(p)};
    }
};

// The first digit selects one of 54 squares. Each further base-4
// digit halves both axes, so truncation works across precision tiers.
U spread(U x) {
    x=(x|x<<16)&0x0000ffff0000ffffULL;
    x=(x|x<<8)&0x00ff00ff00ff00ffULL;
    x=(x|x<<4)&0x0f0f0f0f0f0f0f0fULL;
    x=(x|x<<2)&0x3333333333333333ULL;
    return (x|x<<1)&0x5555555555555555ULL;
}
U address(Vec v) {
    int a=0;
    for(int i=1;i<3;i++) if(abs(v[i])>abs(v[a])) a=i;
    constexpr I N=1<<20;
    auto axis=[&](int i) {
        return min(3*N-1,I((v[i%3]/abs(v[a])+1)*(1.5*N)));
    };
    I x=axis(a+1),y=axis(a+2);
    U tile=(2*a+(v[a]<0))*9+3*(y/N)+x/N;
    return (tile<<40)|spread(x%N)|(spread(y%N)<<1);
}
string encode(Geo g,int error) {
    g.normalize();
    int depth=error==3?20:error==100?15:9;
    U z=address(g.xyz())>>(2*(20-depth));
    int size=depth==20?7:depth==15?6:4;
    // Length carries the tier. Spend the otherwise idle shorter strings.
    if(size!=7 && z<(size==6?7339040224ULL:830584ULL)) --size;
    string out(size,'!');
    while(size) { out[--size]+=z%94; z/=94; }
    return out;
}
Geo decode(string_view code) {
    int depth=code.size()==7?20:code.size()>=5?15:9;
    U z=0;
    for(char c:code) z=z*94+(c-'!');
    I x=0,y=0;
    for(int i=0;i<depth;i++,z>>=2) {
        x|=(z&1)<<i;
        y|=((z>>1)&1)<<i;
    }
    if(z>=54) throw runtime_error("invalid tile");
    int a=z/18;
    Vec v{};
    v[a]=(z/9)%2?-1:1;
    v[(a+1)%3]=2*((z%3)+(x+.5)/(1<<depth))/3-1;
    v[(a+2)%3]=2*((z/3%3)+(y+.5)/(1<<depth))/3-1;
    return {atan2(v[2],hypot(v[0],v[1]))/rad,atan2(v[1],v[0])/rad};
}

struct Point { Geo g; U id; };
struct Box {
    float lo[3]={2,2,2},hi[3]={-2,-2,-2};
    void add(const Box& b) {
        for(int i=0;i<3;i++) {
            lo[i]=min(lo[i],b.lo[i]);
            hi[i]=max(hi[i],b.hi[i]);
        }
    }
    void add(Vec v) {
        for(int i=0;i<3;i++) {
            lo[i]=min(lo[i],float(v[i]));
            hi[i]=max(hi[i],float(v[i]));
        }
    }
    double lower(Vec v) const {
        double d=0;
        for(int i=0;i<3;i++) {
            double t=max(0.,max(lo[i]-v[i],v[i]-hi[i]));
            d+=t*t;
        }
        return d;
    }
};
constexpr U leaf=16,fan=8;
struct View { U start,count,box; };
struct Term { View view; U name,len; };
struct Header { U magic,n,terms,boxes,names,wide,cutoff; };
constexpr U magic=0x415354524132ULL;
struct Row { U key; Point p; I term; };
template<class T> void dump(ofstream& out,const vector<T>& data) {
    if(data.size()) out.write((const char*)data.data(),data.size()*sizeof(T));
}
void build(const char* src,const char* dst) {
    ifstream in(src);
    if(!in) throw runtime_error("cannot read input");
    vector<Row> rows;
    map<string,I> dict;
    string word,id;
    vector<pair<string,U>> wide;
    Point p{};
    while(in>>id>>p.g.lat>>p.g.lon>>word) {
        auto parsed=from_chars(id.data(),id.data()+id.size(),p.id);
        if(parsed.ec==errc::result_out_of_range) {
            wide.emplace_back(id.substr(id.find_first_not_of('0')),rows.size());
        } else if(parsed.ec!=errc{} || parsed.ptr!=id.data()+id.size())
            throw runtime_error("invalid ID");
        p.g.normalize();
        I t=dict.try_emplace(word,dict.size()).first->second;
        rows.push_back({address(p.g.xyz()),p,t});
    }
    if(!in.eof() || rows.size()>UINT32_MAX) throw runtime_error("unsupported input");
    // Oversize IDs sort after all machine integers. Reserve the highest
    // ranks for them, reassigning only machine IDs in the reserved range.
    string overflow;
    U cutoff=UINT64_MAX;
    if(!wide.empty()) {
        for(auto& item:wide) rows[item.second].p.id=0;
        for(auto& item:wide) cutoff-=item.first.size()+1;
        cutoff-=21*rows.size();
        for(U i=0;i<rows.size();++i)
            if(rows[i].p.id>cutoff) wide.emplace_back(to_string(rows[i].p.id),i);
        sort(wide.begin(),wide.end(),[](const auto& a,const auto& b){
            return a.first.size()!=b.first.size()?a.first.size()<b.first.size():a.first<b.first;
        });
        // Offsets are monotone, so the same tie breaker works in both modes.
        for(auto& item:wide) {
            rows[item.second].p.id=cutoff+1+overflow.size();
            overflow+=item.first;
            overflow.push_back(0);
        }
    }
    sort(rows.begin(),rows.end(),[](const Row& a,const Row& b){return a.key<b.key;});
    vector<vector<I>> lists(dict.size());
    vector<Point> points;
    vector<Vec> coords;
    points.reserve(rows.size()); coords.reserve(rows.size());
    for(auto& row:rows) {
        lists[row.term].push_back(points.size());
        points.push_back(row.p);
        coords.push_back(row.p.g.xyz());
    }
    vector<Row>().swap(rows);
    vector<Box> boxes;
    vector<I> posts;
    vector<Term> terms;
    string names;
    auto index=[&](U n,const I* ids) {
        if(n<=leaf) return;
        U base=boxes.size();
        for(U i=0;i<n;i+=leaf) {
            Box b;
            for(U j=i;j<min(n,i+leaf);j++) b.add(coords[ids?ids[j]:j]);
            boxes.push_back(b);
        }
        while(boxes.size()-base>fan) {
            U end=boxes.size();
            for(U i=base;i<end;i+=fan) {
                Box b;
                for(U j=i;j<min(end,i+fan);j++) b.add(boxes[j]);
                boxes.push_back(b);
            }
            base=end;
        }
    };
    index(points.size(),nullptr);
    for(auto& [name,t]:dict) {
        auto& ids=lists[t];
        terms.push_back({{posts.size(),ids.size(),boxes.size()},names.size(),name.size()});
        index(ids.size(),ids.data());
        posts.insert(posts.end(),ids.begin(),ids.end());
        names+=name;
    }
    Header h{magic,points.size(),terms.size(),boxes.size(),names.size(),overflow.size(),cutoff};
    ofstream out;
    out.exceptions(ios::badbit|ios::failbit);
    out.open(dst,ios::binary);
    out.write((char*)&h,sizeof h);
    dump(out,points); dump(out,terms); dump(out,boxes); dump(out,posts);
    out.write(names.data(),names.size());
    out.write(overflow.data(),overflow.size());
    out.close();
}

struct File {
    const Header* h;
    const Point* points;
    const Term* terms;
    const Box* boxes;
    const I* posts;
    const char* names;
    size_t size;
    U cutoff=UINT64_MAX;
    File(const char* path) {
        int fd=open(path,O_RDONLY);
        struct stat st;
        if(fd<0 || fstat(fd,&st) || st.st_size<(off_t)sizeof(Header))
            throw runtime_error("cannot open index");
        size=st.st_size;
        h=(const Header*)mmap(nullptr,size,PROT_READ,MAP_PRIVATE,fd,0);
        close(fd);
        if(h==MAP_FAILED || h->magic!=magic || h->n>UINT32_MAX ||
           h->terms>h->n || h->boxes>2*h->n ||
           size!=sizeof(Header)+h->n*(sizeof(Point)+sizeof(I))+
                 h->terms*sizeof(Term)+h->boxes*sizeof(Box)+h->names+h->wide)
            throw runtime_error("invalid index");
        points=(const Point*)(h+1);
        terms=(const Term*)(points+h->n);
        boxes=(const Box*)(terms+h->terms);
        posts=(const I*)(boxes+h->boxes);
        names=(const char*)(posts+h->n);
        cutoff=h->cutoff;
    }
    ~File(){ munmap((void*)h,size); }
    View lookup(string_view s) const {
        if(s=="-") return {0,h->n,0};
        auto name=[&](const Term& t){return string_view(names+t.name,t.len);};
        auto t=lower_bound(terms,terms+h->terms,s,[&](const Term& t,string_view w){
            return name(t)<w;
        });
        return t==terms+h->terms || name(*t)!=s?View{}:t->view;
    }
};

using Hit=pair<double,U>;
struct Search {
    const File& f;
    Geo q;
    Vec center;
    double phi,c,limit,bound;
    U k,n;
    const I* ids;
    struct Layer { const Box* data; U count; };
    Layer layers[16];
    vector<Hit> hits;
    Search(const File& file,Geo origin):f(file),q(origin),center(q.xyz()),
        phi(q.lat*rad),c(cos(phi)) {}
    void tighten(double d) {
        limit=d;
        // Round the chord threshold outward to cover float boxes,
        // trigonometric roundoff and the haversine's antipodal plateau.
        double chord=d<0 || d>=R*3.141592653589793?2:2*sin(d/(2*R));
        bound=(chord+2e-7)*(chord+2e-7);
    }
    double distance(Geo g) const {
        if(abs(q.lat)==90 || abs(g.lat)==90) return R*(abs(q.lat-g.lat)*rad);
        double dl=g.lon-q.lon+180;
        if(dl<0) dl+=360;
        if(dl>=360) dl-=360;
        double p=g.lat*rad;
        double x=sin((phi-p)/2), y=sin(((dl-180)*rad)/2);
        return 2*R*asin(sqrt(min(1.,x*x+c*cos(p)*(y*y))));
    }
    void scan(U start) {
        for(U i=start;i<min(n,start+leaf);i++) {
            auto& p=f.points[ids?ids[i]:i];
            double d=distance(p.g);
            if(limit>=0 && d>limit) continue;
            Hit h{d,p.id};
            if(!k) { hits.push_back(h); continue; }
            if(hits.size()==k) {
                if(h>=hits.front()) continue;
                pop_heap(hits.begin(),hits.end());
                hits.pop_back();
            }
            hits.push_back(h);
            push_heap(hits.begin(),hits.end());
            if(hits.size()==k) tighten(hits.front().first);
        }
    }
    void visit(int level,U first) {
        auto layer=layers[level];
        pair<double,U> order[fan];
        int m=0;
        for(U i=first;i<min(first+fan,layer.count);i++) {
            double d=layer.data[i].lower(center);
            if(d<=bound) order[m++]={d,i};
        }
        if(k) sort(order,order+m);
        for(int j=0;j<m;j++) {
            auto [d,i]=order[j];
            if(d>bound) break;
            if(level) visit(level-1,i*fan);
            else scan(i*leaf);
        }
    }
    void run(string_view term,U count,double radius) {
        auto v=f.lookup(term);
        n=v.count; k=count;
        ids=term=="-"?nullptr:f.posts+v.start;
        tighten(radius);
        if(n<=leaf) scan(0);
        else {
            int l=0;
            U pos=v.box;
            for(U b=(n+leaf-1)/leaf;;b=(b+fan-1)/fan) {
                layers[l++]={f.boxes+pos,b};
                if(b<=fan) break;
                pos+=b;
            }
            visit(l-1,0);
        }
        sort(hits.begin(),hits.end());
        bool first=true;
        for(auto h:hits) {
            if(!first) cout<<' ';
            if(h.second>f.cutoff) cout<<(f.names+f.h->names+(h.second-f.cutoff-1));
            else cout<<h.second;
            first=false;
        }
        cout<<endl;
    }
};
int main(int argc,char** argv) try {
    ios::sync_with_stdio(false); cin.tie(nullptr);
    cout.precision(17);
    string op=argc>1?argv[1]:"";
    Geo g;
    string s;
    if(op=="build" && argc==4) build(argv[2],argv[3]);
    else if(op=="query" && argc==3) {
        File f(argv[2]);
        U k; double r;
        while(cin>>g.lat>>g.lon>>k>>r>>s) {
            g.normalize();
            Search(f,g).run(s,k,r);
        }
    } else if(op=="encode") {
        double e;
        while(cin>>g.lat>>g.lon>>e) cout<<encode(g,e)<<endl;
    } else if(op=="decode") {
        while(cin>>s) {
            if(s.size()<3 || s.size()>7) throw runtime_error("invalid length");
            g=decode(s);
            cout<<clamp(g.lat,-90.,90.)<<'\t'<<clamp(g.lon,-180.,180.)<<endl;
        }
    } else return 2;
    return 0;
} catch(const exception& e) {
    cerr<<e.what()<<'\n';
    return 1;
}
