#include "storage.h"
int main(int argc,char** argv){
    if(argc!=4 || (string(argv[1])!="sqlite" && string(argv[1])!="native")){
        fprintf(stderr,"usage: copy_store sqlite|native CLOSED_SOURCE NEW_DESTINATION\n");return 2;
    }
    try{
        paged::copyStore(argv[2],argv[3],string(argv[1])=="sqlite"?paged::Backend::SQLite:paged::Backend::Native);
    }catch(const std::exception& e){fprintf(stderr,"copy failed: %s\n",e.what());return 1;}
}
