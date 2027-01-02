#include "V73.h"
#ifdef __hexagon__
#define INFINITY (__builtin_inff())
static inline float fminf(float a, float b) { return a < b ? a : b; }
static inline float fmaxf(float a, float b) { return a > b ? a : b; }
static inline float sqrtf(float x) {
    if (x <= 0.0f) return 0.0f;
    union { float f; uint32_t u; } v = { x };
    v.u = 0x1fbd1df5u + (v.u >> 1);
    float y = v.f;
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    return y;
}
static inline float expf(float x) {
    if (x > 88.37626f) return INFINITY;
    if (x < -87.33655f) return 0.0f;
    float kf = x * 1.4426950408889634f;
    int k = (int)(kf >= 0.0f ? kf + 0.5f : kf - 0.5f);
    float r = x - (float)k * 0.6931471805599453f;
    float p = 1.0f + r * (1.0f + r * (0.5f + r * (0.16666667f + r * (0.041666668f + r * 0.008333334f))));
    union { uint32_t u; float f; } sc;
    sc.u = (uint32_t)(k + 127) << 23;
    return p * sc.f;
}
static inline float erff(float x) {
    float s = x < 0.0f ? -1.0f : 1.0f;
    float ax = x < 0.0f ? -x : x;
    float t = 1.0f / (1.0f + 0.3275911f * ax);
    float y = 1.0f - (((((1.061405429f * t - 1.453152027f) * t) + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t * expf(-ax * ax);
    return s * y;
}
#else
#include <math.h>
#endif
static float real(uint32_t u){union { uint32_t u;float f; } b={u};return b.f;}
static float weight(const NaNode *w,const Half *data,unsigned i){
    return w->i8?((const int8_t*)data)[i]*real(w->param):data[i];
}
static unsigned pos(const NaNode *n,int b,int c,int h,int w){
    return ((b*n->d[1]+c)*n->d[2]+h)*n->d[3]+w;
}
static float dot(const Half *a,const Half *b,int k){
    float s=0;
    for(int i=0;i<k;i++)s+=(float)a[i]*b[i];
    return s;
}
static void reference(const NaNode *n,const NaNode *x,const NaNode *w,Half *y,const Half **a){
    const Half *u=a[0],*v=a[1];
    int B=n->d[0],C=n->d[1],H=n->d[2],W=n->d[3],L=B*C*H*W;
    int I=x->d[1],R=x->d[2],S=x->d[3];
    switch(n->op){
    case NA_MM:case NA_LINEAR:{
        int tx=n->p[5]&1,ty=n->p[5]&2,K=tx?R:S;
        for(int b=0;b<B*C;b++){
            int base=((b/C%w->d[0])*w->d[1]+b%C%w->d[1])*K*W;
            for(int h=0;h<H;h++)for(int j=0;j<W;j++){
                float z=a[2]?a[2][j]:0;
                for(int k=0;k<K;k++)z+=(float)u[b*H*K+(tx?k*H+h:h*K+k)]*
                    weight(w,v,base+(ty?j*K+k:k*W+j));
                y[(b*H+h)*W+j]=z;
            }
        }
        return;
    }
    case NA_CONV:case NA_DECONV:case NA_MAXPOOL:case NA_AVGPOOL:case NA_RESIZE:{
        int s=n->p[0],d=n->p[1],pad=n->p[2],k=n->p[4];
        for(int b=0;b<B;b++)for(int c=0;c<C;c++)for(int r=0;r<H;r++)for(int t=0;t<W;t++){
            int out=pos(n,b,c,r,t);
            if(n->op==NA_RESIZE){
                float h=H==1?0:(float)r*(R-1)/(H-1),j=W==1?0:(float)t*(S-1)/(W-1);
                int iy=fminf(h,R-1),ix=fminf(j,S-1);
                float z=0;
                for(int i=0;i<2;i++)for(int l=0;l<2;l++)
                    z+=u[pos(x,b,c,iy+i<R?iy+i:iy,ix+l<S?ix+l:ix)]*
                       (i?h-iy:1-(h-iy))*(l?j-ix:1-(j-ix));
                y[out]=z;continue;
            }
            int pool=n->op>=NA_MAXPOOL,tr=n->op==NA_DECONV,g=n->p[3];
            int ic=I/g,oc=C/g;
            float z=n->op==NA_MAXPOOL?-INFINITY:(a[2]?a[2][c]:0);
            for(int f=0;f<(pool?1:ic);f++)for(int i=0;i<k;i++)for(int j=0;j<k;j++){
                int h=r*s-pad+i*d,l=t*s-pad+j*d;
                if(tr){
                    h=r+pad-i*d;l=t+pad-j*d;
                    if(h%s||l%s)continue;
                    h/=s;l/=s;
                }
                if(h<0||l<0||h>=R||l>=S)continue;
                int ch=pool?c:c/oc*ic+f;
                float q=u[pos(x,b,ch,h,l)];
                if(pool)z=n->op==NA_MAXPOOL?fmaxf(z,q):z+q;
                else z+=q*weight(w,v,tr?pos(w,ch,c%oc,i,j):pos(w,c,f,i,j));
            }
            y[out]=n->op==NA_AVGPOOL?z/(k*k):z;
        }
        return;
    }
    case NA_LAYER:case NA_RMS:case NA_BATCH:case NA_INSTANCE:{
        int channel=n->op>=NA_BATCH, batch=n->op==NA_BATCH;
        int step=channel?H*W:W, g=batch?3:1;
        for(int i=0;i<L;i+=step){
            int c=i/step%C;
            float mean=0,var=0;
            if(batch){mean=v[c];var=a[2][c];}
            else{
                if(n->op!=NA_RMS){
                    for(int j=0;j<step;j++)mean+=u[i+j];
                    mean/=step;
                }
                for(int j=0;j<step;j++){float z=u[i+j]-mean;var+=z*z;}
                var/=step;
            }
            float scale=1/sqrtf(var+real(n->param));
            for(int j=0;j<step;j++){
                int l=channel?c:j;
                y[i+j]=(u[i+j]-mean)*scale*(a[g]?a[g][l]:1)+(a[g+1]?a[g+1][l]:0);
            }
        }
        return;
    }
    case NA_SDPA:
        for(int i=0;i<L;i+=W){
            int base=i/(H*W)*(H*W);
            float mx=-INFINITY,sum=0;
            for(int j=0;j<H;j++)mx=fmaxf(mx,dot(u+i,v+base+j*W,W));
            for(int j=0;j<H;j++)sum+=expf((dot(u+i,v+base+j*W,W)-mx)/sqrtf(W));
            for(int k=0;k<W;k++){
                float z=0;
                for(int j=0;j<H;j++)z+=expf((dot(u+i,v+base+j*W,W)-mx)/sqrtf(W))*a[2][base+j*W+k];
                y[i+k]=z/sum;
            }
        }
        return;
    case NA_SOFTMAX:
        for(int i=0;i<L;i+=W){
            float mx=-INFINITY,sum=0;
            for(int j=0;j<W;j++)mx=fmaxf(mx,u[i+j]);
            for(int j=0;j<W;j++)sum+=expf(u[i+j]-mx);
            for(int j=0;j<W;j++)y[i+j]=expf(u[i+j]-mx)/sum;
        }
        return;
    case NA_TRANSPOSE:
        for(int i=0;i<L;i++){
            int coord[4]={0},idx=i;
            for(int j=3;j>=0;j--){coord[n->p[j]]=idx%n->d[j];idx/=n->d[j];}
            y[i]=u[pos(x,coord[0],coord[1],coord[2],coord[3])];
        }
        return;
    default:
        for(int i=0;i<L;i++){
            float z=u[i];
            switch(n->op){
            case NA_COPY:y[i]=u[i];break;
            case NA_ADD:y[i]=z+v[i%(na_bytes(w)/2)];break;
            case NA_MUL:y[i]=z*v[i%(na_bytes(w)/2)];break;
            case NA_RELU:y[i]=fmaxf(z,0);break;
            case NA_GELU:y[i]=0.5f*z*(1+erff(z/sqrtf(2)));break;
            case NA_SILU:y[i]=z/(1+expf(-z));break;
            }
        }
    }
}
int na_execute(const NaPlan *m,NaBuffer *b,unsigned count,NaTile hmx,NaTile hvx){
    if(!m||!b||count!=m->count||na_validate(m,sizeof(*m),m->weights))return -1;
    for(unsigned i=0;i<count;i++){
        const NaNode *n=m->node+i;
        if(!b[i].data||b[i].bytes<na_bytes(n)||(!n->i8&&((uintptr_t)b[i].data&1)))return -2;
        if(n->op<=NA_WEIGHT)continue;
        const Half *a[5]={0};
        for(int j=0;j<5;j++)if(n->src[j])a[j]=b[n->src[j]-1].data;
        NaTile tile=n->op<=NA_LINEAR?hmx:hvx;
        if(tile){
            int rc=tile(n,m->node,b[i].data,a);
            if(rc<0)return rc;
            if(!rc)continue;
        }
        reference(n,m->node+n->src[0]-1,n->src[1]?m->node+n->src[1]-1:0,b[i].data,a);
    }
    return 0;
}
// FastRPC method 1 receives plan first and groups remaining args by access.
int na_method1(const NaPlan *p,unsigned size,unsigned sc,NaBuffer *args,unsigned count,
               NaTile hmx,NaTile hvx){
    if(!p||!args||size!=sizeof(*p)||p->count!=count||count>15||
       na_validate(p,size,p->weights))return -1;
    NaBuffer ordered[15];
    unsigned i=0,nin=1;
    for(unsigned write=0;write<2;write++){
        for(unsigned j=0;j<count;j++)
            if((p->node[j].op>NA_WEIGHT)==write)ordered[j]=args[i++];
        if(!write)nin=i+1;
    }
    if(sc!=(0x01000000u|(nin<<16)|((count+1-nin)<<8)))return -2;
    return na_execute(p,ordered,count,hmx,hvx);
}
