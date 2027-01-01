#pragma once
#include "native.h"
#include "mixed.h"

namespace paged {
enum class Backend { SQLite, Native };

// Keep the existing SQLite database and the native journal in distinct stores.
class Storage {
    unique_ptr<Mixed> sql;
    unique_ptr<Native> native;
public:
    explicit Storage(const string& dir,Backend backend=Backend::SQLite,int nativeMiB=8,Layout layout=Layout::Auto,Routing routing=Routing::Off){
        if(backend==Backend::SQLite){
            if(routing!=Routing::Off)throw invalid_argument("Cell routing requires the bounded layout");
            if(fs::exists(dir+"/native"))throw runtime_error("native store: select Native or copy to SQLite");
            sql=make_unique<Mixed>(dir);
        }else{
            if(fs::exists(dir+"/changes.db"))throw runtime_error("SQLite store: select SQLite or copy to Native");
            native=make_unique<Native>(dir,nativeMiB,layout,routing);
        }
    }
    void apply(span<const Point> batch){if(sql)sql->apply(batch);else native->apply(batch);}
    void search(Top& t,Stats& stats){if(sql)sql->search(t,stats);else native->search(t,stats);}
    void checkpoint(Checkpoint mode=Checkpoint::Flush){
        if(native)return native->checkpoint(mode);
        if(mode!=Checkpoint::Flush)throw invalid_argument("Consolidation requires the bounded layout");
        sql->checkpoint();
    }
    template<class F> void eachOverride(F emit){
        if(sql)sql->eachOverride(emit);else native->eachOverride(emit);
    }
};

// Offline copy. Open only private copies so checkpoints, schema creation and
// crash recovery never change the source. The caller must stop source writers.
inline void copyStore(const string& src,const string& dest,Backend target,Layout layout=Layout::Auto){
    require(!fs::exists(dest));
    bool native=fs::is_directory(src+"/native");
    require(native!=fs::exists(src+"/changes.db"));
    require(native==(target==Backend::SQLite));
    string tmp=dest+".copy-XXXXXX";
    require(mkdtemp(tmp.data())!=nullptr);
    try{
        string input=tmp+"/in",output=tmp+"/out";
        require(fs::create_directory(input) && fs::create_directory(output));
        for(int i=0;i<4;i++){
            fs::copy_file(path(src,i),path(output,i));
            fs::create_hard_link(path(output,i),path(input,i));
        }
        if(native)fs::copy(src+"/native",input+"/native",fs::copy_options::recursive);
        else for(string suffix:{"","-wal","-journal"}){
            string file="/changes.db"+suffix;
            if(fs::exists(src+file))fs::copy_file(src+file,input+file);
        }
        {
            Storage from(input,native?Backend::Native:Backend::SQLite,native?128:8);
            Storage to(output,target,8,layout);
            vector<Point> batch;
            from.eachOverride([&](Point p){
                batch.push_back(p);
                if(batch.size()==512){to.apply(batch);batch.clear();}
            });
            if(!batch.empty())to.apply(batch);
            to.checkpoint();
        }
        require(!fs::exists(dest));
        fs::rename(output,dest);
    }catch(...){fs::remove_all(tmp);throw;}
    fs::remove_all(tmp);
}
}
