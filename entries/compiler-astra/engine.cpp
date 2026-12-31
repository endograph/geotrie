#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numbers>
#include <queue>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unordered_map>
#include <unistd.h>
#include <vector>
using namespace std;
using U = uint64_t;
using I = uint32_t;
using Vec = array<double,3>;
constexpr double pi = numbers::pi, rad = pi/180, R = 6371000;
constexpr I any = UINT32_MAX;

struct Geo {
    double lat, lon;
    void normalize() {
        if (abs(lat)==90) lon=0;
        if (lon==180) lon=-180;
    }
    Vec xyz() const {
        double c=cos(lat*rad);
        return {c*cos(lon*rad), c*sin(lon*rad), sin(lat*rad)};
    }
    double distance(Geo p) const {
        if (abs(lat)==90 || abs(p.lat)==90) return R*(abs(lat-p.lat)*rad);
        if (lat==p.lat && (lon==p.lon || abs(lon-p.lon)==360)) return 0;
        double d=p.lon-lon+180;
        if(d<0) d+=360;
        if(d>=360) d-=360;
        double a=sin((lat*rad-p.lat*rad)/2), b=sin(((d-180)*rad)/2);
        return 2*R*asin(sqrt(min(1.,a*a+cos(lat*rad)*cos(p.lat*rad)*(b*b))));
    }
};

// Fixed lengths identify the grid. Longitude never stretches the metric.
constexpr string_view digits="23456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz01IOl!#$%&()*+,-./:;<=>?@[]^_{}~|";
struct Grid { int length, base, rows; };
constexpr Grid grids[]={{7,90,4720000},{6,60,141600},{4,46,1416}};
static_assert(digits.size()>=90);
string encode(Geo p,int e) {
    p.normalize();
    auto [n,b,h]=grids[e==3?0:e==100?1:2];
    U row=min(h-1,int((p.lat+90)*h/180));
    U col=min(2*h-1,int((p.lon+180)*h/180));
    U v=row*(2*h)+col;
    string s(n,' ');
    while(n){s[--n]=digits[v%b]; v/=b;}
    return s;
}
Geo decode(const string& s) {
    for(auto [n,b,h]:grids) if(int(s.size())==n) {
        U v=0;
        for(char c:s) {
            auto x=digits.find(c);
            if(x>=size_t(b)) throw runtime_error("invalid digit");
            v=v*b+x;
        }
        if(v>=2ULL*h*h) throw runtime_error("unused address");
        return {(v/(2*h)+.5)*180/h-90,(v%(2*h)+.5)*180/h-180};
    }
    throw runtime_error("invalid length");
}

struct Point {Geo geo; U id; I term; array<float,3> v;};
struct Box {
    float lo[3]={2,2,2}, hi[3]={-2,-2,-2};
    U mask=0;
    I first=any,last=0;
    void add(const Point& p) {
        for(int j=0;j<3;j++) {lo[j]=min(lo[j],p.v[j]); hi[j]=max(hi[j],p.v[j]);}
        mask|=1ULL<<(p.term%64);
        first=min(first,p.term); last=max(last,p.term);
    }
    void merge(const Box& p) {
        for(int j=0;j<3;j++) {lo[j]=min(lo[j],p.lo[j]); hi[j]=max(hi[j],p.hi[j]);}
        mask|=p.mask; first=min(first,p.first); last=max(last,p.last);
    }
    double span2() const {
        double s=0;
        for(int j=0;j<3;j++){double x=hi[j]-lo[j]; s+=x*x;}
        return s;
    }
    double lower(const Vec& q,I t) const {
        if(t!=any && (t<first || t>last || !(mask&(1ULL<<(t%64))))) return INFINITY;
        double s=0;
        for(int j=0;j<3;j++){
            double x=max({0.,lo[j]-q[j],q[j]-hi[j]});
            s+=x*x;
        }
        return s;
    }
};
struct Node {
    Box box;
    I link,count; // count 0 denotes a pair of consecutive children
};
struct Header {U magic=0x4153545241000001ULL; I nodes=0,words=0; U strings=0;};
struct Bin { Box box; I n=0; };
struct Plan {
    int axis=-1, cut=0;
    double origin=0, scale=0;
    int bucket(const Point& p) const {
        double x=axis==3 ? double(p.term) : double(p.v[axis]);
        return clamp(int((x-origin)*scale),0,11);
    }
};

struct Compiler {
    vector<Point> rows;
    vector<Node> nodes;
    vector<char> data;
    I splits[4]={};
    // Approximate chance of passing a random exact-token filter, conditional
    // on the parent passing. Range helps once the small bitmap saturates.
    static double coverage(const Box& b,const Box& parent) {
        return min(double(popcount(b.mask))/popcount(parent.mask),
                   double(b.last-b.first+1)/(parent.last-parent.first+1));
    }
    Plan choose(Point* p,I n,const Box& b) {
        Plan best;
        double cost=INFINITY;
        for(int axis=0;axis<4;axis++) {
            double low=axis==3?double(b.first):b.lo[axis];
            double high=axis==3?double(b.last):b.hi[axis];
            if(low==high) continue;
            Plan plan{axis,0,low,12/(high-low)};
            Bin bins[12];
            for(I i=0;i<n;i++){
                auto& bin=bins[plan.bucket(p[i])];
                bin.n++; bin.box.add(p[i]);
            }
            Box suffix[12];
            for(int j=11;j>=0;j--) {
                if(j<11) suffix[j]=suffix[j+1];
                suffix[j].merge(bins[j].box);
            }
            Box left;
            I m=0;
            double span=b.span2();
            auto work=[&](const Box& child,I size){
                double area=span ? min(1.,child.span2()/span) : 1.;
                return (size+8.)*(.32+.68*area)*(.25+.75*coverage(child,b));
            };
            for(int j=0;j<11;j++) {
                left.merge(bins[j].box); m+=bins[j].n;
                if(!m || m==n) continue;
                double score=work(left,m)+work(suffix[j+1],n-m);
                if(score<cost){cost=score; best=plan; best.cut=j;}
            }
        }
        return best;
    }
    void put(U x,int width) {
        auto a=reinterpret_cast<const char*>(&x);
        data.insert(data.end(),a,a+width);
    }
    void leaf(I index,Point* p,I n) {
        if(data.size()>UINT32_MAX) throw runtime_error("leaf offset overflow");
        auto& node=nodes[index];
        node.link=I(data.size()); node.count=n;
        // Common high bits of IEEE coordinates need storing just once.
        U a=bit_cast<U>(p->geo.lat), b=bit_cast<U>(p->geo.lon);
        U x=0,y=0,low=p->id,high=low;
        for(I i=0;i<n;i++){
            x|=bit_cast<U>(p[i].geo.lat)^a; y|=bit_cast<U>(p[i].geo.lon)^b;
            low=min(low,p[i].id); high=max(high,p[i].id);
        }
        auto bytes=[](U v){return (bit_width(v)+7)/8;};
        int wa=bytes(x),wb=bytes(y),wi=bytes(high-low),wt=bytes(node.box.last-node.box.first);
        if(!x && !y) sort(p,p+n,[](auto& l,auto& r){return l.id<r.id;});
        put(wa|(wb<<4)|(wi<<8)|(wt<<12),2);
        put(a,8); put(b,8); put(low,8);
        for(I i=0;i<n;i++){
            put(p[i].term-node.box.first,wt);
            put(bit_cast<U>(p[i].geo.lat)^a,wa);
            put(bit_cast<U>(p[i].geo.lon)^b,wb);
            put(p[i].id-low,wi);
        }
    }
    void compile(I index,Point* p,I n,int depth=0) {
        Box b;
        for(I i=0;i<n;i++) b.add(p[i]);
        nodes[index].box=b;
        if(n<=40 || depth>=48) return leaf(index,p,n);
        auto plan=choose(p,n,b);
        if(plan.axis<0) return leaf(index,p,n);
        splits[plan.axis]++;
        auto mid=partition(p,p+n,[&](auto& row){return plan.bucket(row)<=plan.cut;});
        I next=nodes.size();
        nodes[index].link=next;
        nodes.resize(next+2);
        compile(next,p,mid-p,depth+1);
        compile(next+1,mid,n-(mid-p),depth+1);
    }
    void build(const char* src,const char* dest) {
        static_assert(endian::native==endian::little);
        ifstream input(src);
        if(!input) throw runtime_error("input open");
        unordered_map<string,I> dict;
        vector<string> words;
        Point p;
        string term;
        while(input>>p.id>>p.geo.lat>>p.geo.lon>>term) {
            p.geo.normalize();
            auto v=p.geo.xyz();
            for(int j=0;j<3;j++) p.v[j]=v[j];
            auto [it,fresh]=dict.emplace(term,words.size());
            if(fresh) words.push_back(term);
            p.term=it->second;
            rows.push_back(p);
        }
        if(!input.eof()) throw runtime_error("input format");
        sort(words.begin(),words.end());
        vector<I> remap(words.size());
        vector<U> offsets{0};
        for(I i=0;i<words.size();i++) {
            remap[dict.at(words[i])]=i;
            offsets.push_back(offsets.back()+words[i].size());
        }
        for(auto& row:rows) row.term=remap[row.term];
        if(!rows.empty()) {nodes.resize(1); compile(0,rows.data(),rows.size());}
        Header h;
        h.nodes=nodes.size(); h.words=words.size(); h.strings=offsets.back();
        ofstream out(dest,ios::binary);
        out.exceptions(ios::badbit|ios::failbit);
        out.write((char*)&h,sizeof h);
        out.write((char*)nodes.data(),nodes.size()*sizeof(Node));
        out.write((char*)offsets.data(),offsets.size()*8);
        for(auto& word:words) out<<word;
        data.resize(data.size()+8);
        out.write(data.data(),data.size());
        out.close();
        if(getenv("ASTRA_STATS"))
            cerr<<"x y z token splits "<<splits[0]<<' '<<splits[1]<<' '<<splits[2]<<' '<<splits[3]<<" leaf bytes "<<data.size()<<'\n';
    }
};

struct Reader {
    const Header* h;
    const Node* nodes;
    const U* offsets;
    const char *words,*data;
    size_t length;
    Reader(const char* path) {
        int fd=open(path,O_RDONLY);
        struct stat st{};
        if(fd<0 || fstat(fd,&st) || st.st_size<ssize_t(sizeof(Header))) throw runtime_error("index open");
        length=st.st_size;
        h=(const Header*)mmap(nullptr,length,PROT_READ,MAP_PRIVATE,fd,0);
        close(fd);
        if(h==MAP_FAILED || h->magic!=Header{}.magic) throw runtime_error("index version");
        nodes=(const Node*)(h+1);
        offsets=(const U*)(nodes+h->nodes);
        words=(const char*)(offsets+h->words+1);
        data=words+h->strings;
    }
    ~Reader(){munmap((void*)h,length);}
    I findTerm(string_view term) const {
        auto word=[&](I i){return string_view(words+offsets[i],offsets[i+1]-offsets[i]);};
        I lo=0,hi=h->words;
        while(lo<hi) {
            I m=lo+(hi-lo)/2;
            if(word(m)<term) lo=m+1; else hi=m;
        }
        return lo<h->words && word(lo)==term ? lo : any;
    }
    // Eight trailing pad bytes allow unaligned loads even at the final ID.
    static U take(const char*& p,int w) {
        U v;
        memcpy(&v,p,8); p+=w;
        return w==8?v:v&((1ULL<<(8*w))-1);
    }
    static double limit(double meters) {
        if(meters>=pi*R) return INFINITY;
        double chord=2*sin(meters/(2*R))+2e-7;
        return chord*chord;
    }
    using Hit=pair<double,U>;
    vector<Hit> hits;
    void query(Geo q,U k,double radius,const string& term) {
        hits.clear();
        if(!h->nodes) return;
        I t=any;
        if(term!="-"){t=findTerm(term); if(t==any) return;}
        q.normalize();
        Vec v=q.xyz();
        double cap=radius<0?INFINITY:radius, bound=limit(cap);
        using Job=pair<double,I>;
        priority_queue<Job,vector<Job>,greater<Job>> jobs;
        auto enqueue=[&](I i){
            double d=nodes[i].box.lower(v,t);
            if(d!=INFINITY && d<=bound) jobs.emplace(d,i);
        };
        enqueue(0);
        while(!jobs.empty() && jobs.top().first<=bound) {
            auto& node=nodes[jobs.top().second];
            jobs.pop();
            if(!node.count){enqueue(node.link); enqueue(node.link+1); continue;}
            const char* p=data+node.link;
            I widths=take(p,2);
            int wa=widths&15,wb=(widths>>4)&15,wi=(widths>>8)&15,wt=widths>>12;
            U a=take(p,8),b=take(p,8),base=take(p,8);
            bool same=!wa && !wb;
            double d=0;
            if(same) {
                d=q.distance({bit_cast<double>(a),bit_cast<double>(b)});
                if(d>cap) continue;
            }
            for(I i=0;i<node.count;i++) {
                I word=node.box.first+take(p,wt);
                if(t!=any && word!=t){p+=wa+wb+wi;continue;}
                if(!same) {
                    Geo point{bit_cast<double>(a^take(p,wa)),bit_cast<double>(b^take(p,wb))};
                    d=q.distance(point);
                }
                U id=base+take(p,wi);
                if(d>cap) continue;
                Hit hit{d,id};
                if(!k){hits.push_back(hit);continue;}
                if(hits.size()==k) {
                    if(hit>=hits.front()){if(same) break; continue;}
                    pop_heap(hits.begin(),hits.end());
                    hits.pop_back();
                }
                hits.push_back(hit);
                push_heap(hits.begin(),hits.end());
                if(hits.size()==k && hits.front().first<cap) {
                    cap=hits.front().first;
                    bound=limit(cap);
                }
            }
        }
        sort(hits.begin(),hits.end());
    }
};

int main(int argc,char** argv) try {
    ios::sync_with_stdio(false); cin.tie(nullptr);
    cout<<setprecision(17);
    string cmd=argc>1?argv[1]:"",s;
    Geo q;
    if(cmd=="build" && argc==4) Compiler{}.build(argv[2],argv[3]);
    else if(cmd=="query" && argc==3) {
        Reader reader(argv[2]);
        U k; double r;
        while(cin>>q.lat>>q.lon>>k>>r>>s) {
            reader.query(q,k,r,s);
            bool first=true;
            for(auto hit:reader.hits) {
                if(!first) cout<<' ';
                cout<<hit.second;
                first=false;
            }
            cout<<'\n'<<flush;
        }
    } else if(cmd=="encode") {
        int e;
        while(cin>>q.lat>>q.lon>>e) cout<<encode(q,e)<<'\n'<<flush;
    } else if(cmd=="decode") {
        while(cin>>s){q=decode(s); cout<<q.lat<<'\t'<<q.lon<<'\n'<<flush;}
    } else throw runtime_error("expected build, query, encode or decode");
    return 0;
} catch(const exception& e){cerr<<e.what()<<'\n';return 1;}
