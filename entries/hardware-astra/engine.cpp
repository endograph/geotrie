#include <cstring>
#include <algorithm>
#include <array>

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iostream>

#include <numbers>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>
using namespace std;
using U = uint32_t;
using ID = uint64_t;
using V = float __attribute__((vector_size(16)));
using XYZ = array<float,3>;
constexpr double rad = numbers::pi/180, R=6371000;
constexpr U leaf=16;
struct LL {
    double lat,lon;
    void normalize(){
        if(abs(lat)==90) lon=0;
        else if(lon==180) lon=-180;
    }
    XYZ xyz() const {
        double c=cos(lat*rad);
        return {float(c*cos(lon*rad)), float(c*sin(lon*rad)),float(sin(lat*rad))};
    }
};
struct Point { LL ll; ID id; };
struct Ref { U offset, count; }; // node number or first row/posting for leaves
struct Node {
    V low[3], high[3];
    Ref child[4];
};
static_assert(sizeof(Node)==128);
struct Term { Ref ref; ID start; };
struct Header {
    ID magic, nodes, points, terms, bytes;
    Ref root;
    ID pad[10];
};
static_assert(sizeof(Header)==128);
constexpr ID version=0x4153545241000001ULL;
struct Item { XYZ pos; U row; };
struct Builder {
    vector<Node> nodes;
    vector<Item> items;
    Ref tree(U start,U n){
        if(n<=leaf) return {start,n};
        U idx=nodes.size();
        nodes.emplace_back();
        // Bisect twice, choosing a fresh long axis in each half.
        auto split=[&](U a,U b){
            XYZ lo=items[a].pos,hi=lo;
            for(U i=a+1;i<b;i++) for(int d=0;d<3;d++){
                lo[d]=min(lo[d],items[i].pos[d]);
                hi[d]=max(hi[d],items[i].pos[d]);
            }
            int axis=0;
            for(int d=1;d<3;d++) if(hi[d]-lo[d]>hi[axis]-lo[axis]) axis=d;
            U mid=a+(b-a)/2;
            nth_element(items.begin()+a,items.begin()+mid,items.begin()+b,
                [axis](const Item& x,const Item& y){return x.pos[axis]<y.pos[axis];});
            return mid;
        };
        U end=start+n,m=split(start,end);
        U cuts[]={start,split(start,m),m,split(m,end),end};
        Node out{};
        for(int j=0;j<4;j++){
            U a=cuts[j],b=cuts[j+1];
            Ref r=out.child[j]=tree(a,b-a);
            for(int d=0;d<3;d++){
                float l=1,h=-1;
                if(r.count<=leaf){
                    for(U i=a;i<b;i++){
                        l=min(l,items[i].pos[d]); h=max(h,items[i].pos[d]);
                    }
                }else{
                    auto& sub=nodes[r.offset];
                    for(int i=0;i<4;i++){
                        l=min(l,sub.low[d][i]); h=max(h,sub.high[d][i]);
                    }
                }
                out.low[d][j]=l; out.high[d][j]=h;
            }
        }
        nodes[idx]=out;
        return {idx,n};
    }
};
template<class T> void dump(ofstream& f,const vector<T>& data){
    if(!data.empty()) f.write((const char*)data.data(),data.size()*sizeof(T));
}
double number(const char*& s){
    double v;
    auto res=from_chars(s,s+strcspn(s,"\t"),v);
    if(res.ec!=errc{}) throw runtime_error("bad number");
    s=res.ptr;
    if(*s=='\t') ++s;
    return v;
}
ID integer(const char*& s){
    ID v;
    auto res=from_chars(s,s+strcspn(s,"\t"),v);
    if(res.ec!=errc{}) throw runtime_error("bad integer");
    s=res.ptr;
    if(*s=='\t') ++s;
    return v;
}
LL location(const char*& s){
    LL x{number(s),number(s)};
    x.normalize(); return x;
}
void build(const char* src,const char* dest){
    ifstream f(src);
    if(!f) throw runtime_error("cannot open points");
    Builder b;
    vector<Point> input;
    vector<U> tokens;
    unordered_map<string,U> dict;
    string line;
    while(getline(f,line)){
        const char* p=line.c_str();
        ID id=integer(p);
        LL ll=location(p);
        auto it=dict.try_emplace(p,dict.size()).first;
        if(input.size()>=UINT32_MAX-1) throw runtime_error("too many rows");
        b.items.push_back({ll.xyz(),U(input.size())});
        input.push_back({ll,id}); tokens.push_back(it->second);
    }
    U n=input.size();
    Ref root=b.tree(0,n);
    vector<string_view> words;
    for(auto& kv:dict) words.push_back(kv.first);
    sort(words.begin(),words.end());
    vector<U> rank(words.size()),cuts(words.size()+1);
    string names;
    vector<Term> terms;
    for(U j=0;j<words.size();j++){
        rank[dict.at(string(words[j]))]=j;
        terms.push_back({{},names.size()}); names+=words[j];
    }
    for(U t:tokens) ++cuts[rank[t]+1];
    for(U j=1;j<cuts.size();j++) cuts[j]+=cuts[j-1];
    auto cursor=cuts;
    vector<Point> rows(n);
    vector<Item> byTerm(n);
    for(U j=0;j<n;j++){
        Item x=b.items[j];
        rows[j]=input[x.row];
        byTerm[cursor[rank[tokens[x.row]]]++]={x.pos,j};
    }
    b.items.swap(byTerm);
    vector<Item>().swap(byTerm);
    vector<Point>().swap(input);
    for(U j=0;j<words.size();j++) terms[j].ref=b.tree(cuts[j],cuts[j+1]-cuts[j]);
    vector<U> postings;
    postings.reserve(n);
    for(auto x:b.items) postings.push_back(x.row);
    Header h{version,b.nodes.size(),n,terms.size(),names.size(),root,{}};
    ofstream out;
    out.exceptions(ios::badbit|ios::failbit);
    out.open(dest,ios::binary);
    out.write((const char*)&h,sizeof h);
    dump(out,b.nodes); dump(out,rows); dump(out,terms); dump(out,postings);
    out.write(names.data(),names.size()); out.close();
}
struct Index {
    const Header* h;
    const Node* nodes;
    const Point* rows;
    const Term* terms;
    const U* postings;
    const char* names;
    size_t length;
    Index(const char* path){
        int fd=open(path,O_RDONLY);
        struct stat st{};
        if(fd<0 || fstat(fd,&st) || st.st_size<128) throw runtime_error("missing or short index");
        length=st.st_size;
        h=(const Header*)mmap(nullptr,length,PROT_READ,MAP_PRIVATE,fd,0);
        close(fd);
        if(h==MAP_FAILED || h->magic!=version ||
           length!=128+h->nodes*sizeof(Node)+h->points*(sizeof(Point)+sizeof(U))+h->terms*sizeof(Term)+h->bytes)
            throw runtime_error("wrong index format");
        nodes=(const Node*)(h+1);
        rows=(const Point*)(nodes+h->nodes);
        terms=(const Term*)(rows+h->points);
        postings=(const U*)(terms+h->terms);
        names=(const char*)(postings+h->points);
    }
    ~Index(){munmap((void*)h,length);}
    Ref lookup(string_view token) const {
        U l=0,r=h->terms;
        while(l<r){
            U m=l+(r-l)/2;
            auto a=terms[m].start,b=m+1<h->terms?terms[m+1].start:h->bytes;
            int cmp=token.compare(string_view(names+a,b-a));
            if(!cmp) return terms[m].ref;
            if(cmp<0) r=m; else l=m+1;
        }
        return {};
    }
};
using Hit=pair<double,ID>;
struct Search {
    const Index& db;
    vector<Hit> hits;
    LL q;
    XYZ pos;
    double radius,phi,cosPhi;
    float limit;
    ID k;
    explicit Search(const Index& db):db(db){}
    void tighten(double d){
        if(d<0 || d>=numbers::pi*R) {limit=5; return;}
        double chord=2*sin(d/(2*R))+2e-6;
        limit=float(chord*chord);
    }
    double distance(LL x) const {
        if(abs(q.lat)==90 || abs(x.lat)==90) return R*(abs(q.lat-x.lat)*rad);
        double delta=x.lon-q.lon;
        if(q.lat==x.lat && (delta==0 || abs(delta)==360)) return 0;
        double t=delta+180;
        if(t<0) t+=360;
        else if(t>=360) t-=360;
        double p=x.lat*rad;
        // The inflated chord cutoff is also safe for a fast scalar reject.
        double dy=phi-p;
        if(dy*dy > 2.468*limit) return -1; // (pi/2)^2 bounds angle^2/chord^2
        double a=sin(dy/2),b=sin(((t-180)*rad)/2);
        double c=cosPhi*cos(p);
        if(4*(a*a+c*(b*b))>limit) return -1;
        double h=pow(a,2.)+c*pow(b,2.);
        return (2*R)*asin(sqrt(min(1.,h)));
    }
    void consider(const Point& x){
        double d=distance(x.ll);
        if(d<0 || (radius>=0 && d>radius)) return;
        Hit v{d,x.id};
        if(!k){hits.push_back(v);return;}
        if(hits.size()==k){
            if(v>=hits.front()) return;
            pop_heap(hits.begin(),hits.end());
            hits.back()=v;
        } else hits.push_back(v);
        push_heap(hits.begin(),hits.end());
        if(hits.size()==k) tighten(hits.front().first);
    }
    template<bool filtered> void visit(Ref r){
        if(r.count<=leaf){
            for(U i=r.offset;i<r.offset+r.count;i++)
                consider(db.rows[filtered?db.postings[i]:i]);
            return;
        }
        const Node& node=db.nodes[r.offset];
        V score{};
        for(int d=0;d<3;d++){
            V lo=node.low[d]-pos[d],hi=pos[d]-node.high[d];
            V diff=(lo>hi)?lo:hi;
            diff=(diff>V{})?diff:V{};
            score+=diff*diff;
        }
        struct Choice{float bound; U slot;};
        Choice order[4];
        int n=0;
        for(U j=0;j<4;j++) if(score[j]<=limit){
            int at=n++;
            while(k && at && order[at-1].bound>score[j]){
                order[at]=order[at-1]; --at;
            }
            order[at]={score[j],j};
        }
        for(int j=0;j<n;j++){
            if(order[j].bound>limit) break;
            visit<filtered>(node.child[order[j].slot]);
        }
    }
    void query(const char* p){
        hits.clear();
        q=location(p); k=integer(p); radius=number(p);
        bool filtered=strcmp(p,"-")!=0;
        Ref r=filtered?db.lookup(p):db.h->root;
        if(!r.count) return;
        if(k>=r.count) k=0;
        pos=q.xyz(); phi=q.lat*rad; cosPhi=cos(phi); tighten(radius);
        if(filtered) visit<true>(r); else visit<false>(r);
        sort(hits.begin(),hits.end());
    }
};
struct Grid { ID height,base,width; };
// Equal angular steps with a spare margin below the diagonal bound.
constexpr Grid grids[]={{4750000,90,7},{142000,64,6},{1420,48,4}};
constexpr char alphabet[]="23456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnpqrstuvwxyz01IOlo-_!#$%&()*+,./:;<=>?@[]^{}|~";
static_assert(sizeof(alphabet)==91);
string encode(const char* s){
    LL ll=location(s);
    double e=number(s);
    auto g=grids[e==3?0:e==100?1:2];
    ID y=min(g.height-1,ID((ll.lat+90)*g.height/180));
    ID x=min(2*g.height-1,ID((ll.lon+180)*g.height/180));
    ID value=y*2*g.height+x;
    string result(g.width,' ');
    for(auto it=result.rbegin();it!=result.rend();++it){
        *it=alphabet[value%g.base]; value/=g.base;
    }
    return result;
}
LL decode(string_view code){
    for(auto g:grids) if(code.size()==g.width){
        ID value=0;
        for(char c:code){
            auto digit=string_view(alphabet,g.base).find(c);
            if(digit==string_view::npos) throw runtime_error("bad code");
            value=value*g.base+digit;
        }
        if(value>=2*g.height*g.height) break;
        return {(value/(2*g.height)+.5)*180/g.height-90,
                (value%(2*g.height)+.5)*180/g.height-180};
    }
    throw runtime_error("bad code");
}
int main(int argc,char** argv) try {
    ios::sync_with_stdio(false);
    cin.tie(nullptr);
    cout.precision(17);
    string cmd=argc>1?argv[1]:"",line;
    if(cmd=="build" && argc==4) build(argv[2],argv[3]);
    else if(cmd=="query" && argc==3){
        using Clock=chrono::steady_clock;
        bool profile=getenv("ASTRA_TIMING")!=nullptr;
        vector<long long> times;
        auto start=Clock::now();
        Index db(argv[2]);
        auto openNS=chrono::duration_cast<chrono::nanoseconds>(Clock::now()-start).count();
        Search search(db);
        string answer;
        while(getline(cin,line)){
            if(profile) start=Clock::now();
            search.query(line.c_str());
            if(profile) times.push_back(chrono::duration_cast<chrono::nanoseconds>(Clock::now()-start).count());
            answer.clear();
            for(auto hit:search.hits){
                if(!answer.empty()) answer+=' ';
                char buf[24];
                answer.append(buf,to_chars(buf,buf+sizeof buf,hit.second).ptr);
            }
            cout<<answer<<'\n'<<flush;
        }
        if(profile){
            cerr<<openNS<<'\n';
            for(auto ns:times) cerr<<ns<<'\n';
        }
    } else if(cmd=="encode"){
        while(getline(cin,line)) cout<<encode(line.c_str())<<'\n'<<flush;
    } else if(cmd=="decode"){
        while(getline(cin,line)){
            auto ll=decode(line);
            cout<<ll.lat<<'\t'<<ll.lon<<'\n'<<flush;
        }
    } else throw runtime_error("usage: run build POINTS INDEX | query INDEX | encode | decode");
    return 0;
} catch(const exception& e){cerr<<e.what()<<'\n'; return 1;}
