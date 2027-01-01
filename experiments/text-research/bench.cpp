#include "search.h"
#include "../../earth/text.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
using namespace textgeo;
using Clock=chrono::steady_clock;
using namespace std;

// Direct string comparisons, no dictionary, tree, heap or early termination by rank.
Hits oracle(const vector<Row>& rows,const Query& q) {
    Hits out;
    for (unsigned i=0;i<rows.size();i++) {
        double d=0;
        for (int j=0;j<3;j++) {
            double delta=rows[i].p[j]-q.p[j];
            d+=delta*delta;
        }
        if (d>q.limit) continue;
        bool ok=true;
        for (auto& p:q.prefixes) if (!p.empty()) {
            bool found=false;
            for (auto& w:rows[i].words) if (w.starts_with(p)) { found=true; break; }
            if (!found) { ok=false; break; }
        }
        if (ok) out.emplace_back(d,i);
    }
    sort(out.begin(),out.end());
    if (out.size()>q.k) out.resize(q.k);
    return out;
}

void checks() {
    mt19937 gen(831);
    Words words={"coffee","c","co","café","cafeteria","shop","ショップ","ショコラ","東京","東","bar","car"};
    vector<Row> rows;
    for (unsigned size:{0,1,63,64,65,255,256,257,2000,4097}) {
        while (rows.size()<size) {
            Row r{earth::spot(int(gen()%181)-90,int(gen()%361)-180),{"coffee"}};
            if (gen()%3==0) r.p=earth::spot(90,0);
            if (gen()%9==0) r.p=earth::spot(0,180);
            for (int j=0;j<3;j++) r.words.push_back(words[gen()%words.size()]);
            rows.push_back(r);
        }
        Index a(rows,Spatial),b(rows,Postings),c(rows,Integrated);
        for (int i=0;i<600;i++) {
            Query q{earth::spot(int(gen()%181)-90,int(gen()%361)-180),4.1,gen()%45,{}};
            if (i%5==0) q.p=earth::spot(90,120);
            if (i%5==1) q.p=earth::spot(0,-180);
            if (i%3==0) q.limit=0;
            if (i%3==1 && size) q.limit=squared(rows[gen()%size].p,q.p);
            if (i%7==0) q.limit=nextafter(q.limit,-1.);
            if (i%11==0) q.k=size+1;
            Words prefixes={"co","coffee","caf","ショ","東","x","bar","b","c","","cof","café"};
            for (int j=0;j<i%4;j++) q.prefixes.push_back(prefixes[gen()%prefixes.size()]);
            auto expected=oracle(rows,q);
            if (c.search(q,true)!=expected) throw logic_error("adaptive");
            for (auto index:{&a,&b,&c}) if (index->search(q)!=expected) throw logic_error("edge test");
        }
    }
    cerr<<"6000 edge and random queries passed on all plans\n";
}

Words remaining(istream& s) {
    Words words;
    for (string w;s>>w;) words.push_back(w);
    return words;
}
const char* names[]={"spatial","postings","integrated","adaptive"};
int main(int argc,char** argv) {
    checks();
    if (argc>1 && string(argv[1])=="test") return 0;
    vector<Row> rows;
    vector<Query> queries;
    vector<string> groups;
    ifstream places("data/rows"),work("data/queries");
    string line;
    double lat,lon,radius;
    while (getline(places,line)) {
        istringstream in(line);
        if (!(in>>lat>>lon)) throw runtime_error("row");
        rows.push_back({earth::spot(lat,lon),remaining(in)});
    }
    while (getline(work,line)) {
        istringstream in(line);
        string group;
        unsigned k;
        if (!(in>>group>>lat>>lon>>radius>>k)) throw runtime_error("query");
        groups.push_back(group);
        queries.push_back({earth::spot(lat,lon),earth::chord2(radius),k,remaining(in)});
    }
    if (rows.empty() || queries.empty()) throw runtime_error("run prepare.py");
    vector<Hits> answers;
    for (auto& q:queries) answers.push_back(oracle(rows,q));
    // Verify the supported header separately from the frozen timing implementations.
    {
        vector<earth::text::Row> input;
        for (auto& r:rows) input.push_back({r.p,r.words});
        earth::text::Index index(input);
        for (unsigned i=0;i<queries.size();i++) {
            auto& q=queries[i];
            if (index.search({q.p,q.limit,q.k,q.prefixes})!=answers[i])
                throw logic_error("earth/text.h mismatch "+to_string(i));
        }
        cerr<<"earth/text.h passed "<<queries.size()<<" queries\n";
    }
    if (argc>1) return 0;
    vector<unsigned> order(queries.size());
    iota(order.begin(),order.end(),0);
    ofstream builds("data/build.csv"),times("data/times.csv");
    builds<<"trial,position,plan,rows,ns,bytes\n";
    times<<"trial,id,group,hits,order,spatial_ns,postings_ns,integrated_ns,adaptive_ns\n";
    mt19937 rng(390);
    array<Plan,3> plans{Spatial,Postings,Integrated};
    unique_ptr<Index> indexes[3];
    // Balanced Latin square: each position and each ordered adjacency once per cycle.
    int orders[4][4]={{0,1,3,2},{1,2,0,3},{2,3,1,0},{3,0,2,1}};
    for (int trial=0;trial<12;trial++) {
        for (auto& p:indexes) p.reset();
        for (int j=0;j<3;j++) {
            Plan p=plans[j];
            auto start=Clock::now();
            indexes[p]=make_unique<Index>(rows,p);
            auto dt=chrono::duration_cast<chrono::nanoseconds>(Clock::now()-start).count();
            builds<<trial<<','<<j<<','<<names[p]<<','<<rows.size()<<','<<dt<<','<<indexes[p]->memory()<<'\n';
        }
        for (auto& p:indexes) for (unsigned i:order)
            if (p->search(queries[i])!=answers[i]) throw logic_error("warmup "+to_string(i));
        for (unsigned i:order) if (indexes[Integrated]->search(queries[i],true)!=answers[i])
            throw logic_error("adaptive warmup");
        shuffle(order.begin(),order.end(),rng);
        vector<array<long long,4>> elapsed(queries.size());
        for (int p:orders[trial%4]) {
            for (unsigned i:order) {
                auto start=Clock::now();
                auto hits=indexes[p==3 ? 2 : p]->search(queries[i],p==3);
                elapsed[i][p]=chrono::duration_cast<chrono::nanoseconds>(Clock::now()-start).count();
                if (hits!=answers[i]) throw logic_error("timed mismatch");
            }
        }
        for (unsigned i:order) {
            times<<trial<<','<<i<<','<<groups[i]<<','<<answers[i].size()<<','<<trial%4;
            for (auto dt:elapsed[i]) times<<','<<dt;
            times<<'\n';
        }
        next_permutation(plans.begin(),plans.end());
        cerr<<"trial "<<trial<<" passed\n";
    }
    if (!times.flush() || !builds.flush()) throw runtime_error("write failed");
}
