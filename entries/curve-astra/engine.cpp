#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string_view>
#include <stdexcept>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <map>
#include <queue>
#include <string>
#include <vector>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
using namespace std;
using U=uint32_t;
using Wide=uint64_t;
constexpr double pi=3.14159265358979323846, rad=pi/180, R=6371000;
struct Geo {
    double lat,lon;
    void normalize(){ if(abs(lat)==90) lon=0; else if(lon==180) lon=-180; }
};
// Some iostream implementations set failbit on valid subnormal input.
bool read_geo(istream& in,Geo& p){
    string a,b;
    if(!(in>>a>>b)) return false;
    p={strtod(a.c_str(),nullptr),strtod(b.c_str(),nullptr)};
    return true;
}
using XYZ=array<double,3>;
XYZ unit(Geo p){
    double c=cos(p.lat*rad);
    return {c*cos(p.lon*rad), c*sin(p.lon*rad), sin(p.lat*rad)};
}
double square(double v){return v*v;}
double distance_m(Geo a,Geo b){
    if(abs(a.lat)==90 || abs(b.lat)==90) return R*(abs(a.lat-b.lat)*rad);
    double d=fmod(b.lon-a.lon+180,360.);
    if(d<0) d+=360;
    double p=a.lat*rad,q=b.lat*rad;
    double h=square(sin((p-q)/2))+cos(p)*cos(q)*square(sin((d-180)*rad/2));
    return 2*R*asin(sqrt(min(1.,h)));
}

// Each binary curve prefix owns a contiguous interval. Both children
// follow their own locally selected axis schedule.
struct Point {Geo geo; Wide id;};
struct Box {
    array<float,3> lo{2,2,2},hi{-2,-2,-2};
    void add(XYZ p){
        for(int j=0;j<3;j++){
            lo[j]=min(lo[j],float(p[j])); hi[j]=max(hi[j],float(p[j]));
        }
    }
    void merge(const Box& b){
        for(int j=0;j<3;j++){
            lo[j]=min(lo[j],b.lo[j]); hi[j]=max(hi[j],b.hi[j]);
        }
    }
    double bound(XYZ q) const {
        double d=0;
        for(int j=0;j<3;j++){
            // Float centers round to nearest. Enlarge before pruning.
            d+=square(max({0.,lo[j]-q[j]-6e-8,q[j]-hi[j]-6e-8}));
        }
        return d;
    }
};
struct Node {Box box; U right=0,end=0;};
struct Term {Wide name; U begin,end,root,size;};
struct Header {Wide magic,n,nodes,terms;};
constexpr Wide magic=0x4355525645310001ULL;
static_assert(sizeof(Point)==24 && sizeof(Node)==32 && sizeof(Term)==24);
struct Row {Point p; XYZ xyz; U token;};
constexpr U leaf=24;
struct Builder {
    vector<Row> rows;
    vector<Node> nodes;
    vector<U> postings;
    // Try 15 cuts per axis. Minimize expected squared diameter under
    // empirical query mass, with bounded imbalance for worst-case depth.
    U split(U l,U r,int& axis){
        constexpr int bins=16;
        XYZ low=rows[l].xyz,high=low;
        for(U i=l+1;i<r;i++) for(int j=0;j<3;j++){
            low[j]=min(low[j],rows[i].xyz[j]); high[j]=max(high[j],rows[i].xyz[j]);
        }
        double best=INFINITY,cut=0;
        axis=0;
        for(int j=0;j<3;j++){
            double span=high[j]-low[j];
            if(span<1e-15) continue;
            struct Bin { Box b; U n=0;
                void merge(const Bin& x){b.merge(x.b); n+=x.n;}
                double cost()const{
                    double d=0;
                    for(int t=0;t<3;t++) d+=square(double(b.hi[t])-b.lo[t]);
                    return d*n;
                }
            };
            Bin hist[bins],suffix[bins+1];
            for(U i=l;i<r;i++){
                auto& h=hist[min(bins-1,int((rows[i].xyz[j]-low[j])/span*bins))];
                h.n++; h.b.add(rows[i].xyz);
            }
            for(int t=bins-1;t>=0;t--){
                suffix[t]=suffix[t+1]; suffix[t].merge(hist[t]);
            }
            Bin prefix;
            for(int t=1;t<bins;t++){
                prefix.merge(hist[t-1]);
                if(min(prefix.n,suffix[t].n)*4ULL<r-l) continue;
                double cost=prefix.cost()+suffix[t].cost();
                if(cost<best){best=cost; axis=j; cut=low[j]+span*t/bins;}
            }
        }
        auto first=rows.begin();
        if(isfinite(best)){
            U m=partition(first+l,first+r,[&](const Row& x){return x.xyz[axis]<cut;})-first;
            if(min(m-l,r-m)*4ULL>=r-l) return m;
        }
        for(int j=1;j<3;j++) if(high[j]-low[j]>high[axis]-low[axis]) axis=j;
        U m=l+(r-l)/2;
        nth_element(first+l,first+m,first+r,[&](const Row& a,const Row& b){
            return a.xyz[axis]<b.xyz[axis];
        });
        return m;
    }
    U pack(U l,U r,bool filtered=false,U reverse=0){
        U ix=nodes.size();
        nodes.emplace_back();
        Node n;
        n.end=r;
        if(r-l<=leaf){
            for(U i=l;i<r;i++) n.box.add(rows[filtered?postings[i]:i].xyz);
        }else{
            U m=l+(r-l)/2;
            int axis=0;
            if(!filtered){
                m=split(l,r,axis);
                if(reverse & (1u<<axis)){
                    rotate(rows.begin()+l,rows.begin()+m,rows.begin()+r);
                    m=l+(r-m);
                }
            }
            U left=pack(l,m,filtered,reverse);
            n.right=pack(m,r,filtered,reverse^(1u<<((axis+1)%3)));
            n.box=nodes[left].box;
            n.box.merge(nodes[n.right].box);
        }
        nodes[ix]=n;
        return ix;
    }
    void build(const char* src,const char* dst){
        ifstream in(src);
        in.exceptions(ios::badbit);
        if(!in) throw runtime_error("points");
        map<string,U> ids;
        Row row;
        string token;
        while(in>>row.p.id && read_geo(in,row.p.geo) && in>>token){
            row.p.geo.normalize(); row.xyz=unit(row.p.geo);
            row.token=ids.emplace(token,U(ids.size())).first->second;
            rows.push_back(row);
        }
        if(!in.eof()) throw runtime_error("input");
        pack(0,rows.size());
        vector<vector<U>> lists(ids.size());
        for(U i=0;i<rows.size();i++) lists[rows[i].token].push_back(i);
        vector<Term> terms;
        string names;
        for(auto& item:ids){
            auto& list=lists[item.second];
            U l=postings.size();
            postings.insert(postings.end(),list.begin(),list.end());
            U r=postings.size();
            terms.push_back({names.size(),l,r,r-l<=leaf?0:pack(l,r,true),U(item.first.size())});
            names+=item.first;
        }
        Header h{magic,rows.size(),nodes.size(),terms.size()};
        ofstream out;
        out.exceptions(ios::badbit|ios::failbit);
        out.open(dst,ios::binary);
        auto emit=[&](auto* ptr,size_t n){if(n) out.write((const char*)ptr,n*sizeof(*ptr));};
        emit(&h,1); emit(nodes.data(),nodes.size()); emit(terms.data(),terms.size());
        for(auto& x:rows) emit(&x.p,1);
        emit(postings.data(),postings.size()); emit(names.data(),names.size());
        out.close();
    }
};

struct Index {
    const Node* nodes;
    const Term* terms;
    const Point* points;
    const U* postings;
    const char* names;
    Wide count;
    explicit Index(const char* path){
        int fd=open(path,O_RDONLY);
        struct stat st;
        if(fd<0 || fstat(fd,&st) || st.st_size<32) throw runtime_error("index");
        auto h=(const Header*)mmap(nullptr,st.st_size,PROT_READ,MAP_PRIVATE,fd,0);
        close(fd);
        if(h==MAP_FAILED || h->magic!=magic) throw runtime_error("format");
        nodes=(const Node*)(h+1);
        terms=(const Term*)(nodes+h->nodes);
        count=h->terms;
        points=(const Point*)(terms+count);
        postings=(const U*)(points+h->n);
        names=(const char*)(postings+h->n);
    }
    using Hit=pair<double,Wide>;
    vector<Hit> hits;
    void query(Geo q,Wide k,double radius,const string& token){
        hits.clear();
        q.normalize();
        XYZ xyz=unit(q);
        bool filtered=token!="-";
        U root=0,begin=0,end=nodes[0].end;
        if(filtered){
            auto name=[&](const Term& t){return string_view(names+t.name,t.size);};
            auto t=lower_bound(terms,terms+count,token,[&](const Term& a,const string& b){return name(a)<b;});
            if(t==terms+count || name(*t)!=token) return;
            root=t->root; begin=t->begin; end=t->end;
        }
        auto chord=[](double d){
            return d<0 || d>=pi*R ? INFINITY : 4*square(sin(d/(2*R)))+1e-13;
        };
        double limit=chord(radius);
        if(k>=end-begin) k=0;
        auto scan=[&](U l,U r){
            for(U i=l;i<r;i++){
                auto& p=points[filtered?postings[i]:i];
                double d=distance_m(q,p.geo);
                if(radius>=0 && d>radius) continue;
                Hit hit{d,p.id};
                if(!k) hits.push_back(hit);
                else {
                    if(hits.size()==k){
                        if(hit>=hits.front()) continue;
                        pop_heap(hits.begin(),hits.end()); hits.pop_back();
                    }
                    hits.push_back(hit); push_heap(hits.begin(),hits.end());
                    if(hits.size()==k) limit=chord(hits.front().first);
                }
            }
        };
        auto visit=[&](auto& self,U i,U l)->void{
            const Node& n=nodes[i];
            if(!n.right){scan(l,n.end);return;}
            U a=i+1,b=n.right,m=nodes[a].end;
            double da=nodes[a].box.bound(xyz),db=nodes[b].box.bound(xyz);
            if(da<=db){
                if(da<=limit) self(self,a,l);
                if(db<=limit) self(self,b,m);
            }else{
                if(db<=limit) self(self,b,m);
                if(da<=limit) self(self,a,l);
            }
        };
        if(end-begin<=leaf || (!k && radius<0)) scan(begin,end);
        else visit(visit,root,begin);
        sort(hits.begin(),hits.end());
    }
};

// Boustrophedon rings. The cumulative count is analytic, avoiding
// a millions-of-rows decoder table. Extra sectors cover band edges.
struct Rings {
    Wide bands;
    double step;
    explicit Rings(double e):bands(ceil(pi*R/(sqrt(2.)*e*.9999))),step(pi/bands){}
    Wide start(Wide i)const{
        double s=sin(i*step/2);
        return Wide(floor(4*pi*s*s/(step*step)))+5*i;
    }
    Wide rank(Geo p)const{
        p.normalize();
        Wide i=min(bands-1,Wide((p.lat+90)*rad/step)),a=start(i),n=start(i+1)-a;
        Wide j=min(n-1,Wide((p.lon+180)/360*n));
        return a+(i%2?n-1-j:j);
    }
    Geo center(Wide x)const{
        Wide i=0,h=bands;
        while(h-i>1){
            Wide m=(h+i)/2;
            if(start(m)<=x) i=m; else h=m;
        }
        Wide a=start(i),n=start(i+1)-a,j=x-a;
        if(i%2) j=n-1-j;
        return {(i+.5)*180/bands-90,(j+.5)*360/n-180};
    }
};
constexpr Wide base=94;
Wide capacity(int digits){
    Wide v=1;
    while(digits--) v*=base;
    return v;
}
// Assign the shorter strings to a belt centered on the equator.
Wide offset(Wide size,int digits){
    return digits==7?0:(size-capacity(digits))/2;
}
string encode(Geo p,double e){
    Rings grid(e);
    Wide size=grid.start(grid.bands);
    int digits=e==3?7:e==100?5:3;
    Wide x=(grid.rank(p)+size-offset(size,digits))%size;
    if(x>=capacity(digits)){x-=capacity(digits);digits++;}
    string s(digits,'!');
    while(digits){s[--digits]+=x%base;x/=base;}
    return s;
}
Geo decode(const string& code){
    int n=code.size();
    if(n<3 || n>7) throw runtime_error("length");
    Rings grid(n==7?3:n>=5?100:10000);
    Wide x=0,size=grid.start(grid.bands);
    for(unsigned char c:code) x=x*base+(c-33);
    if(n%2==0) x+=capacity(n-1);
    if(x>=size) throw runtime_error("code");
    return grid.center((x+offset(size,n%2?n:n-1))%size);
}
int main(int argc,char** argv){
    ios::sync_with_stdio(false); cin.tie(nullptr); cout.precision(17);
    string cmd=argc>1?argv[1]:"";
    Geo p;
    string s;
    double d;
    if(cmd=="build" && argc==4) Builder{}.build(argv[2],argv[3]);
    else if(cmd=="query" && argc==3){
        Index index(argv[2]);
        Wide k;
        string radius;
        while(read_geo(cin,p) && cin>>k>>radius>>s){
            d=strtod(radius.c_str(),nullptr);
            index.query(p,k,d,s);
            bool first=true;
            for(auto hit:index.hits){
                if(!first) cout<<' ';
                cout<<hit.second;
                first=false;
            }
            cout<<endl;
        }
    }else if(cmd=="encode"){
        while(read_geo(cin,p) && cin>>d) cout<<encode(p,d)<<endl;
    }else if(cmd=="decode"){
        while(cin>>s){p=decode(s);cout<<p.lat<<'\t'<<p.lon<<endl;}
    }else return 1;
}
