#pragma once
struct Probe {uint64_t hash=0,candidates=0,visited=0;double median=0,p99=0;};
template<class DB> Probe probe(DB& db,bool hot){
    mt19937 rng(81073);
    Probe p;
    Stats stats;
    vector<double> times;
    for(int i=0;i<1000;i++){
        auto axis=[&](){return hot?Side/4+int(rng()%8192):int(rng()%Side);};
        Top t({axis(),axis(),0},array{1000,5000,20000}[rng()%3]);
        auto start=Clock::now();db.search(t,stats);
        times.push_back(elapsed(start));
        p.hash=p.hash*31+t.n;
        for(int j=0;j<t.n;j++)p.hash=p.hash*71+t.hits[j].first*19+t.hits[j].second;
    }
    p.candidates=stats.candidates;p.visited=stats.visited;
    sort(times.begin(),times.end());p.median=times[499];p.p99=times[989];return p;
}
