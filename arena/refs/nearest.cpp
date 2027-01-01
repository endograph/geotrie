#include <fstream>
#include <iostream>
#include <memory>
#include <nanoflann.hpp>
#include <s2/s2closest_point_query.h>
#include <s2/s2latlng.h>
using namespace std;
struct Cloud {
    vector<S2Point> points;
    vector<int> ids;
    size_t kdtree_get_point_count() const { return points.size(); }
    double kdtree_get_pt(size_t i, size_t j) const { return points[i][j]; }
    template<class T> bool kdtree_get_bbox(T&) const { return false; }
};
using Tree = nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double,Cloud>,Cloud,3>;
using Query = S2ClosestPointQuery<int>;
int group(const string& t) { return t=="-"?0:t=="coffee"?1:t=="shopab"?2:-1; }
int main(int argc,char** argv) {
    bool s2 = string(argv[1])=="s2";
    Cloud data[3];
    S2PointIndex<int> index[3];
    unique_ptr<Query> search[3];
    unique_ptr<Tree> trees[3];
    double a,b,r; int id,k; string t;
    ifstream input("points");
    while(input>>id>>a>>b>>t) {
        auto p=S2LatLng::FromDegrees(a,b).ToPoint();
        for(int i:{0,group(t)}) if(i>=0) {
            if(s2) index[i].Add(p,id);
            else { data[i].points.push_back(p); data[i].ids.push_back(id); }
        }
    }
    for(int i=0;i<3;++i) {
        if(s2) {
            search[i]=make_unique<Query>(&index[i]);
            search[i]->mutable_options()->set_max_results(10);
        } else trees[i]=make_unique<Tree>(3,data[i],nanoflann::KDTreeSingleIndexAdaptorParams(16));
    }
    if (argc>2 && string(argv[2])=="size") {
        size_t bytes=0;
        for(int i=0;i<3;++i) {
            if(s2) bytes+=index[i].SpaceUsed();
            else bytes+=trees[i]->usedMemory(*trees[i])+sizeof(Tree)
                     +data[i].points.capacity()*sizeof(S2Point)+data[i].ids.capacity()*sizeof(int);
        }
        cout<<bytes<<endl;
        return 0;
    }
    while(cin>>a>>b>>k>>r>>t) {
        auto p=S2LatLng::FromDegrees(a,b).ToPoint();
        int i=group(t);
        if(s2) {
            Query::PointTarget target(p);
            for(auto& hit:search[i]->FindClosestPoints(&target)) cout<<hit.data()<<' ';
        } else {
            uint32_t ids[10]; double d[10],q[]={p[0],p[1],p[2]};
            auto n=trees[i]->knnSearch(q,10,ids,d);
            for(size_t j=0;j<n;j++) cout<<data[i].ids[ids[j]]<<' ';
        }
        cout<<endl;
    }
}
