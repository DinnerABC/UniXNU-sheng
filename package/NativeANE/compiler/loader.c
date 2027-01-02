#include "../abi/NativeAneAbi.h"
#include <IOKit/IOKitLib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc,char **argv){
    NaPlan p;
    if(argc!=2||fread(&p,1,sizeof p,stdin)!=sizeof p||na_validate(&p,sizeof p,p.weights))return 1;
    size_t size=sizeof p+p.weights;
    unsigned char *buf=malloc(size);
    if(!buf)return 2;
    memcpy(buf,&p,sizeof p);
    if(fread(buf+sizeof p,1,p.weights,stdin)!=p.weights||getc(stdin)!=EOF){free(buf);return 3;}
    int rc=0;
    if(!strcmp(argv[1],"push")){
        io_service_t s=IOServiceGetMatchingService(kIOMainPortDefault,IOServiceMatching("ANEScheduler"));
        io_connect_t c=0;
        uint64_t token=0;
        size_t len=sizeof token;
        if(!s||IOServiceOpen(s,mach_task_self(),0,&c)||
           IOConnectCallStructMethod(c,NA_LOAD,buf,size,&token,&len)||len!=sizeof token||!token)rc=4;
        else printf("%llu\n",(unsigned long long)token);
        if(c)IOServiceClose(c);
        if(s)IOObjectRelease(s);
    }
    free(buf);
    return rc;
}
