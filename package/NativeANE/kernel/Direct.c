#include "Direct.h"
int na_rpc(void *ctx,NaRaw raw,const NaPlan *p,const NaMap *m){
    if(!raw||!m||!p||p->count>15||na_validate(p,sizeof(*p),p->weights))return -1;
    NaDma dma[15];
    unsigned count=0,nin=1;
    for(unsigned write=0;write<2;write++){
        for(unsigned i=0;i<p->count;i++){
            const NaNode *n=p->node+i;
            if((n->op>NA_WEIGHT)!=write)continue;
            if(!m[i].lease||!m[i].iova||m[i].iova>UINT32_MAX||
               (m[i].iova&4095)||(m[i].span&4095)||m[i].span<na_bytes(n)||
               m[i].span>(1ull<<32)-m[i].iova)return -2;
            dma[count++]=(NaDma){(uint32_t)m[i].iova,(uint32_t)m[i].span,na_bytes(n)};
        }
        if(!write)nin=count+1;
    }
    return raw(ctx,0x01000000|(nin<<16)|((count+1-nin)<<8),p,dma,count);
}
