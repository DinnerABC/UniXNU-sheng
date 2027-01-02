#include "NativeANE.h"
int na_load(NaQueue *q,const NaPlan *p,uint32_t len,uint32_t weights,uint64_t token,NaCdsp c){
    // q is zero-initialized, p an immutable kernel copy, weights cached by ctx.
    if(!q||q->count||!token||!c.pin||!c.drop||!c.invoke||!c.base||
       c.base>=c.end||c.end>(1ull<<32)||na_validate(p,len,weights))return -1;
    q->loaded++;q->plan=*p;q->token=token;q->cdsp=c;q->head=0;
    return 0;
}
static void release(NaQueue *q,NaJob *j,unsigned n){
    while(n){
        NaMap *m=&j->map[--n];
        if(m->lease)q->cdsp.drop(q->cdsp.ctx,m->lease);
        *m=(NaMap){0};
    }
}
int na_submit(NaQueue *q,const NaRun *r){
    if(!q||!r||!r->token||r->token!=q->token||q->count>=4)return -1;
    NaJob *j=&q->jobs[(q->head+q->count)%4];
    NaCdsp *c=&q->cdsp;
    for(unsigned i=0;i<q->plan.count;i++){
        const NaNode *n=q->plan.node+i;
        NaMap *m=j->map+i;
        *m=(NaMap){0};
        if(!!r->port[i]!=(n->op==NA_INPUT||n->output)||
           c->pin(c->ctx,i,r->port[i],n,m)||!m->lease||!m->backing||
           m->iova<c->base||m->iova>=c->end||(m->iova&4095)||(m->span&4095)||
           m->span<na_bytes(n)||m->span>c->end-m->iova){
            release(q,j,i+1);return -2;
        }
        for(unsigned k=0;k<i;k++){
            NaMap *b=j->map+k;
            if(m->backing==b->backing||(m->iova<b->iova+b->span&&b->iova<m->iova+m->span)){
                release(q,j,i+1);return -3;
            }
        }
    }
    j->cookie=r->cookie;q->count++;
    return 0;
}
int na_step(NaQueue *q,NaDone *out,int cancel){
    if(!q||!q->count||!out)return -1;
    NaJob *j=q->jobs+q->head;
    int status=cancel?-4:q->cdsp.invoke(q->cdsp.ctx,&q->plan,j->map);
    if(!cancel){
        q->invoked++;
        if(status)q->failed++;else q->completed++;
    }
    *out=(NaDone){j->cookie,status,0};
    release(q,j,q->plan.count);
    q->head=(q->head+1)%4;q->count--;
    return 0;
}
int na_sync(NaQueue *q,const NaRun *r,NaDone *out){
    if(!q||!out||q->count||na_submit(q,r))return -1;
    return na_step(q,out,0)?-1:out->status;
}
static uint32_t le(const uint8_t *p){
    return p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
// Kernel snapshot only. Resolve uses the existing client's authorized surface table.
int na_eval13(NaQueue *q,const void *buf,uint32_t len,NaRun *r,uint32_t (*resolve)(void *,uint32_t,int)){
    const uint8_t *b=buf;
    if(!q||!q->token||!b||len<0x360||len>0x1ac0||!resolve||!r||le(b+0x50)||
       (le(b)|((uint64_t)le(b+4)<<32))!=q->token)return -1;
    uint32_t ni=le(b+0x3c),no=le(b+0x44),in=0,out=0;
    if(ni>64||no>64)return -1;
    *r=(NaRun){0};r->token=q->token;
    for(unsigned i=0;i<q->plan.count;i++){
        const NaNode *n=q->plan.node+i;
        if(!n->output&&n->op!=NA_INPUT)continue;
        if(n->output?out>=no:in>=ni)return -1;
        uint32_t id=le(b+(n->output?0x260+4*out++:0x60+4*in++));
        if(!id||!(r->port[i]=resolve(q->cdsp.ctx,id,n->output != 0)))return -1;
    }
    return in==ni&&out==no?0:-1;
}
// Virtual evaluate compatibility. Never relay failed requests to a daemon.
int na_dispatch13(NaQueue *q,const void *buf,uint32_t len,void *reply,uint32_t capacity,
                  uint32_t (*resolve)(void *,uint32_t,int)){
    if(!q||!reply||capacity<48)return -1;
    q->evaluate++;
    NaRun r;
    NaDone done;
    int rc=na_eval13(q,buf,len,&r,resolve);
    if(!rc)rc=na_sync(q,&r,&done);
    if(rc)q->rejected++;
    uint64_t fields[6]={rc==0,(uint32_t)rc,0,0,0,0};
    __builtin_memcpy(reply,fields,sizeof fields);
    return rc;
}
