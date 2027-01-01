// Only the worker publishes after open. A paused merge pins its inputs while
// foreground flushes prepend newer runs to the durable directory.
bool draining=false;
uint64_t interruptions=0;
void commitPart(const string& tmp,uint64_t gen,unsigned level,const Runs& inputs,
                const function<void()>& pause={}){
    using namespace native_detail;
    auto fresh=make_shared<Run>(tmp,level,true,pause);
    if(routed)fresh->indexCells(grid,pause);
    auto path=part(dir,gen,level);
    require(rename(tmp.c_str(),path.c_str())==0);
    directory.sync();
    auto next=make_shared<Runs>(*runs);
    auto start=searchSpan(*next,inputs);
    next->insert(next->erase(start,start+inputs.size()),fresh);
    install(dir,directory,*next);
    if(inputs.empty())require(unlink(journal(gen).c_str())==0);
    for(auto& r:inputs)fs::remove(part(dir,r->h.epoch,r->level));
    lock_guard lock(state);
    runs=next;
    outputBytes+=sizeof(Directory)+2*sizeof(native_detail::Header)+16*fresh->h.count;
    ++flushes;
    if(inputs.empty())frozen.reset();
    cv.notify_all();
}
static Runs::iterator searchSpan(Runs& next,const Runs& inputs){
    if(inputs.empty())return next.begin();
    auto it=std::search(next.begin(),next.end(),inputs.begin(),inputs.end());
    require(it!=next.end());
    return it;
}
void flushPart(const Table& source,uint64_t gen){
    auto tmp=dir+"/flushing";
    native_detail::merge(tmp,gen,nullptr,source);
    commitPart(tmp,gen,0,{});
}
bool serviceFlush(bool interrupt){
    unique_lock lock(state);
    if(!frozen || runs->size()>=31)return false;
    auto src=frozen;
    auto gen=epoch-1;
    if(interrupt)++interruptions;
    lock.unlock();
    flushPart(*src,gen);
    return true;
}
void runBounded(){
    Table empty(1,grid);
    while(true){
        if(serviceFlush(false))continue;
        unique_lock lock(state);
        if(stop)return; // Unpublished tables remain recoverable from the journal.
        size_t n=runs->size(),first=0,last=0;
        if(draining && !frozen){
            if(n>1)last=n;
            else {draining=false;cv.notify_all();}
        }else if(n>=24){
            first=n-8;last=n;
        }else{
            for(size_t i=3;i<n;i++){
                unsigned level=runs->at(i)->level;
                if(level<63 && runs->at(i-1)->level==level &&
                   runs->at(i-2)->level==level && runs->at(i-3)->level==level){
                    first=i-3;last=i+1;break;
                }
            }
        }
        if(!last){
            cv.wait(lock,[&]{return stop || frozen || draining;});
            continue;
        }
        Runs inputs(runs->begin()+first,runs->begin()+last);
        lock.unlock();
        auto gen=inputs.front()->h.epoch;
        // Level is also the filename discriminator. Never overwrite a live part.
        unsigned level=(inputs.front()->level+1)%64;
        auto pause=[&]{serviceFlush(true);};
        auto tmp=dir+"/compacting";
        native_detail::fold(tmp,gen,inputs,inputs.size(),empty,pause);
        commitPart(tmp,gen,level,inputs,pause);
    }
}
