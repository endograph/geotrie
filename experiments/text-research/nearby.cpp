// One-shot adapter for nearby.py. Input is already normalized.
#include "../../earth/text.h"
#include <fstream>
#include <iostream>
#include <sstream>
using namespace std;
using namespace earth::text;

int main() {
    ifstream input("data/rows");
    vector<Row> rows;
    string line, word;
    double lat,lon,radius;
    unsigned k;
    while (getline(input,line)) {
        istringstream in(line);
        if (!(in>>lat>>lon)) return 1;
        rows.push_back({earth::spot(lat,lon),{}});
        while (in>>word) rows.back().words.push_back(word);
    }
    if (rows.empty() || !(cin>>lat>>lon>>radius>>k)) return 1;
    Query q{earth::spot(lat,lon),earth::chord2(radius),k,{}};
    while (cin>>word) q.prefixes.push_back(word);
    Index index(rows);
    for (auto [d,id]:index.search(q))
        cout<<id<<' '<<round(2*earth::radius*asin(min(1.,sqrt(d)/2)))<<'\n';
}
