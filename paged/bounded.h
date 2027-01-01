#pragma once
namespace paged::native_detail {
constexpr uint64_t boundedMagic=0x47544e424e440001ULL;
struct Directory {
    uint64_t magic=boundedMagic,count=0;
    struct Entry {uint64_t epoch,level;} entries[32]{};
};
inline string part(const string& dir,uint64_t epoch,unsigned level){
    return dir+"/part-"+to_string(epoch)+"-"+to_string(level);
}
inline Runs loadParts(const string& dir){
    Directory d;
    File(dir+"/segment",O_RDONLY).readAt(&d,sizeof(d),0);
    require(d.magic==boundedMagic && d.count<=size(d.entries));
    Runs result;
    for(size_t i=0;i<d.count;i++){
        auto [epoch,level]=d.entries[i];
        require(epoch && level<=63 && (result.empty() || epoch<result.back()->h.epoch));
        auto r=make_shared<Run>(part(dir,epoch,level),level,true);
        require(r->h.epoch==epoch);
        result.push_back(r);
    }
    return result;
}
inline void install(const string& dir,File& directory,const Runs& runs){
    Directory d;
    require(runs.size()<=size(d.entries));
    for(auto& r:runs)d.entries[d.count++]={r->h.epoch,r->level};
    auto tmp=dir+"/installing";
    File f(tmp,O_CREAT|O_TRUNC|O_WRONLY);
    f.writeAll(&d,sizeof(d));f.sync();
    require(rename(tmp.c_str(),(dir+"/segment").c_str())==0);
    directory.sync();
}
}
