#pragma once
#include <cstdio>
#include <cstdlib>
#ifndef __APPLE__
#include <unistd.h>
#endif
#include <sys/resource.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif

inline long peak(){
    rusage r{};
    getrusage(RUSAGE_SELF,&r);
#ifdef __APPLE__
    return r.ru_maxrss;
#else
    return r.ru_maxrss*1024;
#endif
}
inline long rss(){
#ifdef __APPLE__
    mach_task_basic_info_data_t t{};
    mach_msg_type_number_t count=MACH_TASK_BASIC_INFO_COUNT;
    if(task_info(mach_task_self(),MACH_TASK_BASIC_INFO,(task_info_t)&t,&count)!=KERN_SUCCESS)abort();
    return t.resident_size;
#else
    long total,resident;
    FILE* f=fopen("/proc/self/statm","r");
    if(!f || fscanf(f,"%ld%ld",&total,&resident)!=2)abort();
    fclose(f);
    return resident*sysconf(_SC_PAGESIZE);
#endif
}
