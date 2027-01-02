/* Opt-in v73 compute-resource ownership and FP16 tile probe. */
#include <HAP_compute_res.h>
#include <HAP_power.h>
extern void hmx_dot(const H *,const H *,H *,U,const U *);
extern L HAP_perf_get_time_us(void);
static U hmx_client, hmx_powered;
static int hmx_shutdown(void) {
    if (!hmx_powered) return 0;
    int rc=HAP_power_destroy(&hmx_client);
    if(!rc) hmx_powered=0;
    return rc;
}
#if BH_WORKERS == 1
static U busy;
#endif

#include <hexagon_types.h>
#include <hexagon_protos.h>
typedef HVX_Vector Vec;

// Shuffle two adjacent K tiles at once. Weight rows are N, each word
// holds two consecutive K values. Use the not-yet-live C tile as scratch.
static void pack_a(const H *x,H *a,U rows,U n)
{
    for(U i=0;i<rows;i+=32) for(U j=0;j<n;j+=64) {
        U tile=i*n+j*32;
        for(U k=0;k<32;k+=2) {
            const H *row=x+(i+k)*n+j;
            HVX_VectorPair pair=Q6_W_vshuff_VVR(*(const Vec *)(row+n),*(const Vec *)row,-2);
            *(Vec *)(a+tile+32*k)=Q6_V_lo_W(pair);
            *(Vec *)(a+tile+1024+32*k)=Q6_V_hi_W(pair);
        }
    }
}
static void pack_b(const H *w,H *b,Vec *tmp,U rows,U n) {
    for(U i=0;i<rows;i+=32) for(U j=0;j<n;j+=64) {
        U tile=i*n+j*32;
        for(U k=0;k<32;++k) tmp[k]=*(const Vec *)(w+(i+k)*n+j);
        for(U stride=1;stride<32;stride*=2)
            for(U g=0;g<32;g+=stride*2) for(U k=g;k<g+stride;++k) {
                HVX_VectorPair pair=Q6_W_vshuff_VVR(tmp[k+stride],tmp[k],-4*(int)stride);
                tmp[k]=Q6_V_lo_W(pair);
                tmp[k+stride]=Q6_V_hi_W(pair);
            }
        for(U k=0;k<32;++k) ((Vec *)(b+tile))[k]=tmp[__builtin_bitreverse32(k)>>27];
    }
}
static void unpack_tiles(const H *c,H *y,U rows,U n,U stride)
{
    for(U i=0;i<rows;i+=2) for(U j=0;j<n;j+=64) {
        const H *tile=c+(i/32)*32*n+j*32+(i%32)*32;
        HVX_VectorPair pair=Q6_W_vdeal_VVR(*(const Vec *)(tile+1024),*(const Vec *)tile,-2);
        *(Vec *)(y+i*stride+j)=Q6_V_lo_W(pair);
        *(Vec *)(y+(i+1)*stride+j)=Q6_V_hi_W(pair);
    }
}

// Keep K intact so each sum is rounded to half exactly once. The same
// VTCM allocation, power vote and locks serve every panel of a dispatch.
static void panels(const H *x,const H *w,H *y,H *a,U m,U n,U k,
                   U mr,U nr,int prepacked,int *r) {
    H *b=a+mr*k,*c=b+nr*k;
    U *scale=(U *)(c+mr*nr);
    for(U i=0;i<64;i++) scale[i]=i<32?0x3c00U:0U;
    r[11]=r[12]=r[13]=0;
    for(U j=0;j<n;j+=nr) {
        U cols=n-j<nr?n-j:nr;
        L start=HAP_perf_get_time_us();
        if(prepacked) {
            const Vec *src=(const Vec *)(w+j*k);
            for(U v=0;v<cols*k/64;v++) ((Vec *)b)[v]=src[v];
        } else pack_b(w+j*k,b,(Vec *)c,cols,k);
        for(U i=0;i<m;i+=mr) {
            U rows=m-i<mr?m-i:mr;
            if(i==0 || mr<m) pack_a(x+i*k,a,rows,k);
            L packed=HAP_perf_get_time_us();
            for(U u=0;u<rows/32;u++) for(U v=0;v<cols/32;v++)
                hmx_dot(a+u*k*32,b+v*k*32,c+(u*cols/32+v)*1024,k*64-1,scale);
            L dot=HAP_perf_get_time_us();
            unpack_tiles(c,y+i*n+j,rows,cols,n);
            r[11]+=(U)(packed-start);
            r[12]+=(U)(dot-packed);
            start=HAP_perf_get_time_us();
            r[13]+=(U)(start-dot);
        }
    }
}

static int hmx_execute(BhRpcArg *p,int compute,int *status,const Op *op,int prepacked)
{
    U m=0,n=0,k=0;
    if(op) {
        m=op->m; n=op->n; k=op->k;
    } else if (compute) {
        if (!p[0].buf.pv || p[0].buf.nLen!=sizeof(U)) return BAD;
        m=k=n=*(U *)p[0].buf.pv;
        if (!n || n>512 || n%32) return BAD;
        for (int i=1;i<=2;++i)
            if (!p[i].buf.pv || p[i].buf.nLen!=n*n*2) return BAD;
    }
    U mr=m>512?512:m,nr=n>512?512:n;
    BhRpcBuf out=p[compute?3:0].buf;
    if (!out.pv || out.nLen!=(status?0:128)+m*n*2) return BAD;
    int *r=status?status:out.pv;
    for (int i=0;i<32;++i) r[i]=-1;
    r[0]=73;
    HAP_power_request_t vote={0};
    vote.type=HAP_power_set_HMX;
    vote.hmx.power_up=TRUE;
    compute_res_attr_t attr;
    U ctx=0;
    r[1]=hmx_powered?0:HAP_power_set(&hmx_client,&vote);
    if (r[1]) goto cleanup;
    hmx_powered=1;
    if ((r[2]=HAP_compute_res_attr_init(&attr))) goto cleanup;
    if ((r[3]=HAP_compute_res_attr_set_vtcm_param(&attr,2*((mr+nr)*k+mr*nr)+4096,1))) goto cleanup;
    if ((r[4]=HAP_compute_res_attr_set_hmx_param(&attr,1))) goto cleanup;
    ctx=HAP_compute_res_acquire(&attr,100000);
    r[5]=ctx!=0;
    if (!ctx) goto cleanup;
    uintptr_t mem=(uintptr_t)HAP_compute_res_attr_get_vtcm_ptr(&attr);
    r[6]=mem!=0;
    if (!mem) goto cleanup;
    if ((r[7]=HAP_compute_res_hmx_lock(ctx))) goto cleanup;
    if (compute) {
        H *a=(H *)((mem+2047)&~(uintptr_t)2047);
        const H *x=p[1].buf.pv,*w=p[2].buf.pv;
        H *y=status?(H *)out.pv:(H *)(r+32);
        int vec=!(n%64 || k%64 || (((uintptr_t)x|(uintptr_t)w|(uintptr_t)y)&127));
        if(vec && qurt_hvx_lock(1)) vec=0;
        r[14]=vec;
        if(vec) panels(x,w,y,a,m,n,k,mr,nr,prepacked,r);
        else if(!op) {
            H *b=a+n*n,*c=b+n*n;
            U *scale=(U *)(c+n*n);
            for(U i=0;i<64;i++) scale[i]=i<32?0x3c00U:0U;
            L start=HAP_perf_get_time_us();
            for(U i=0;i<n;++i) for(U j=0;j<n;++j) {
                U tile=(i/32*n/32+j/32)*1024;
                a[tile+(i%32)/2*64+(j%32)*2+i%2]=x[i*n+j];
                b[tile+(j%32)/2*64+(i%32)*2+j%2]=w[i*n+j];
            }
            L packed=HAP_perf_get_time_us();
            for(U i=0;i<n/32;++i) for(U j=0;j<n/32;++j)
                hmx_dot(a+i*n*32,b+j*n*32,c+(i*n/32+j)*1024,n*64-1,scale);
            L dot=HAP_perf_get_time_us();


            for(U i=0;i<n;++i) for(U j=0;j<n;++j)
                y[i*n+j]=c[(i/32*n/32+j/32)*1024+(i%32)/2*64+(j%32)*2+i%2];
            r[11]=(U)(packed-start);
            r[12]=(U)(dot-packed);
            r[13]=(U)(HAP_perf_get_time_us()-dot);
        }
        r[15]=vec?qurt_hvx_unlock():0;
    }
    r[8]=HAP_compute_res_hmx_unlock(ctx);
cleanup:
    if(ctx) r[9]=HAP_compute_res_release(ctx);
    r[10]=op?0:hmx_shutdown();
    return 0;
}

// Existing method 3 already validated shape and byte ranges. Never
// narrow MM32 or change fused op semantics. Fall back on failed acquisition
// only after all acquired resources have been released successfully.
static int hmx_job(const Job *job,int prepacked)
{
    U n=job->d.n;
    BhRpcArg a[4]={0};
    a[0].buf=(BhRpcBuf){&n,sizeof(n)};
    a[1].buf=(BhRpcBuf){(void *)job->x,job->z.xb};
    a[2].buf=(BhRpcBuf){(void *)job->w,job->z.wb};
    a[3].buf=(BhRpcBuf){job->y,job->z.yb};
    int r[32];
    if(hmx_execute(a,1,r,&job->d,prepacked)) return BAD;
    if(r[10] || (r[5]==1 && r[9]) || (r[7]==0 && (r[8] || r[15]))) return BAD;
    return r[7]==0 && r[14]==1 ? 0 : -1;
}
