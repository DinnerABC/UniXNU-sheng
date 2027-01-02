#include "../abi/NativeAneAbi.h"
static int same(const NaNode *a,const NaNode *b) {
    for(int i=0;i<4;i++) if(a->d[i]!=b->d[i])return 0;
    return 1;
}
static int positive(uint32_t bits){return bits>=0x00800000 && bits<0x7f800000;}
static int spatial(const NaNode *n, const NaNode *x,const NaNode *w) {
    uint32_t s=n->p[0],d=n->p[1],p=n->p[2],g=n->p[3],k=n->p[4];
    if(!s||s>64||!d||d>64||p>64||!k||k>64||!g||n->d[0]!=x->d[0])return 0;
    if(w){
        int tr=n->op==NA_DECONV;
        uint32_t a=tr?n->d[1]:x->d[1], b=tr?x->d[1]:n->d[1];
        if(a%g||b%g||w->d[0]!=b||w->d[1]!=a/g||w->d[2]!=k||w->d[3]!=k)return 0;
    }else if(g!=1||d!=1||n->d[1]!=x->d[1]||p>=k)return 0;
    for(int i=2;i<4;i++){
        int64_t in=x->d[i],eff=(k-1)*d+1;
        if(n->op==NA_DECONV){
            if((in-1)*s+eff-2*p!=n->d[i])return 0;
        }else if(in+2*p<eff||(in+2*p-eff)/s+1!=n->d[i])return 0;
    }
    return 1;
}
int na_validate(const NaPlan *m,uint32_t size,uint32_t weights){
    if(!m||size!=sizeof(*m)||m->magic!=NA_MAGIC||m->version!=NA_VERSION||
       !m->count||m->count>NA_MAX||weights!=m->weights||weights>NA_LIMIT)return -1;
    uint32_t inputs=0,outputs=0,total=0;
    for(uint32_t i=0;i<m->count;i++){
        const NaNode *n=m->node+i,*a[5]={0};
        uint32_t bytes=n->i8?1:2;
        for(int j=0;j<4;j++){
            if(!n->d[j]||n->d[j]>65535||n->d[j]>NA_LIMIT/bytes)return -2;
            bytes*=n->d[j];
        }
        if(bytes>NA_LIMIT-total||n->output>1||n->i8>1)return -2;
        total+=bytes;
        outputs+=n->output;
        if(n->op!=NA_WEIGHT&&(n->i8||n->offset))return -3;
        for(int j=0;j<5;j++)if(n->src[j]){
            if(n->src[j]>i)return -4;
            a[j]=m->node+n->src[j]-1;
            if(a[j]->i8&&(j!=1||n->op<NA_CONV||n->op>NA_LINEAR))return -4;
        }
        const NaNode *x=a[0],*w=a[1];
        if(n->op<=NA_WEIGHT){
            if(n->output||x||w||a[2]||a[3]||a[4])return -3;
            if(n->op==NA_INPUT)inputs++;
            else if(n->offset>weights||bytes>weights-n->offset||
                    (n->i8?!positive(n->param):(n->offset&1)))return -3;
            continue;
        }
        if(!x)return -4;
        unsigned mask=1, vector=0;
        switch(n->op){
        case NA_CONV: case NA_DECONV:
            if(!w||!spatial(n,x,w))return -5;
            mask=7; vector=n->d[1];break;
        case NA_MM: case NA_LINEAR:{
            unsigned f=n->p[5];
            if(!w||f>3||(n->op==NA_LINEAR&&f!=2))return -5;
            for(int j=0;j<2;j++)if(n->d[j]!=x->d[j]||(w->d[j]!=1&&w->d[j]!=n->d[j]))return -5;
            if(n->d[2]!=x->d[2+(f&1)]||n->d[3]!=w->d[3-(f>>1)]||
               x->d[3-(f&1)]!=w->d[2+(f>>1)])return -5;
            mask=n->op==NA_MM?3:7; vector=n->d[3];break;
        }
        case NA_LAYER: case NA_RMS: case NA_BATCH: case NA_INSTANCE:
            if(!positive(n->param)||!same(n,x))return -5;
            if(n->op==NA_BATCH&&(!w||!a[2]))return -5;
            mask=n->op==NA_BATCH?31:7;
            vector=n->d[n->op<=NA_RMS?3:1];break;
        case NA_SDPA:
            if(!w||!a[2]||!same(n,x)||!same(n,w)||!same(n,a[2]))return -5;
            mask=7;break;
        case NA_MAXPOOL:case NA_AVGPOOL:
            if(!spatial(n,x,0))return -5;
            break;
        case NA_RESIZE:
            if(x->d[0]!=n->d[0]||x->d[1]!=n->d[1])return -5;
            break;
        case NA_COPY:if(na_bytes(n)!=na_bytes(x))return -5;break;
        case NA_TRANSPOSE:{
            unsigned used=0;
            for(int j=0;j<4;j++){
                if(n->p[j]>=4||n->d[j]!=x->d[n->p[j]])return -5;
                used|=1u<<n->p[j];
            }
            if(used!=15)return -5;
            break;
        }
        case NA_ADD:case NA_MUL:
            if(!w||(!same(n,w)&&na_bytes(w)!=2))return -5;
            mask=3;
            /* fall through */
        case NA_SOFTMAX: case NA_RELU:case NA_GELU:case NA_SILU:
            if(!same(n,x))return -5;
            break;
        default:return -6;
        }
        for(unsigned j=1;j<5;j++)if(a[j]){
            if(!(mask&(1u<<j)))return -4;
            if(vector&&(j>=2||n->op>=NA_LAYER)&&na_bytes(a[j])!=2*vector)return -5;
        }
    }
    return inputs&&outputs?0:-7;
}
