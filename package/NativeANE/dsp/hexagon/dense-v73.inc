// Method 11. One VTCM lease per bounded burst. The immutable host plan
// stores [header line, (packed N x K half weights, N half biases)...].
typedef struct {
    U ctx;
    H *tiles,*weights,*hidden;
    U rows, streaming;
    int locked;
} DenseLease;

static int dense_begin(DenseLease *lease, const BhSparse *s, U nw, U nx, U ny)
{
    const BhDense *spec=(const BhDense *)s;
    U rows=spec->rows;
    if(!rows) rows=BH_BATCH;
    if(rows!=32 && rows!=64) return BAD;
    lease->rows=rows;
    if(!s->layers || s->layers>BH_LAYERS || (s->relu|spec->silu|spec->gelu)>>s->layers ||
       (s->relu&(spec->silu|spec->gelu)) || (spec->silu&spec->gelu) ||
       !s->k || s->k>BH_DENSE_COLS || s->k%64 || nx!=BH_LINE+2*rows*s->k) return BAD;
    U bytes=BH_LINE, k=s->k, words=0, total=0, hidden=0;
    for(U i=0;i<s->layers;i++) {
        U n=s->n[i];
        if(!n || n>BH_DENSE_COLS || n%64) return BAD;
        bytes+=2*n*(k+1);
        total+=k*n;
        if(total>BH_STREAM_WORDS) return BAD;
        if(i+1<s->layers && n*rows>hidden) hidden=n*rows;
        U need=rows*(k+n);
        if(need>words) words=need;
        k=n;
    }
    if(bytes!=nw || ny!=BH_LINE+2*rows*k) return BAD;
    if(spec->kind==BH_PRENORM) {
        if(rows!=32 || s->k!=64 || s->layers!=8 || s->relu || spec->silu || spec->gelu ||
           !(spec->ln_eps>0) || !(spec->rms_eps>0) ||
           !__builtin_isfinite(spec->ln_eps) || !__builtin_isfinite(spec->rms_eps)) return BAD;
        for(U i=0;i<8;i++) if(s->n[i]!=64) return BAD;
        hidden=6*2048;
    } else if(spec->kind>BH_BATCH) return BAD;
    // Reserve one 512-column VTCM window for nonresident weights.
    lease->streaming=total>BH_DENSE_WORDS;
    if(lease->streaming) total=512*BH_DENSE_COLS;
    HAP_power_request_t vote={0};
    vote.type=HAP_power_set_HMX;
    vote.hmx.power_up=TRUE;
    if(!hmx_powered && HAP_power_set(&hmx_client,&vote)) return BAD;
    hmx_powered=1;
    compute_res_attr_t attr;
    if(HAP_compute_res_attr_init(&attr) ||
       HAP_compute_res_attr_set_vtcm_param(&attr,(words+hidden+total+1024)*2+4096,1) ||
       HAP_compute_res_attr_set_hmx_param(&attr,1)) return BAD;
    lease->ctx=HAP_compute_res_acquire(&attr,100000);
    if(!lease->ctx) return BAD;
    uintptr_t ptr=(uintptr_t)HAP_compute_res_attr_get_vtcm_ptr(&attr);
    if(!ptr || HAP_compute_res_hmx_lock(lease->ctx)) return BAD;
    lease->locked=1;
    lease->tiles=(H *)((ptr+2047)&~(uintptr_t)2047);
    // All activations are packed into A before the next output overwrites hidden.
    lease->hidden=lease->tiles+words;
    lease->weights=lease->hidden+hidden+1024;
    return 0;
}

static int dense_end(DenseLease *lease,int rc)
{
    if(lease->locked && HAP_compute_res_hmx_unlock(lease->ctx)) rc=BAD;
    if(lease->ctx && HAP_compute_res_release(lease->ctx)) rc=BAD;
    return rc;
}

// Hold the prepacked weights in VTCM until burst retirement. Bias rows
// stay in the read-only DMA buffer to preserve 2 KiB tile alignment.
static void dense_upload(DenseLease *lease,const BhSparse *s,const H *w)
{
    if(lease->streaming) return;
    Vec *dst=(Vec *)lease->weights;
    U k=s->k;
    for(U i=0;i<s->layers;i++) {
        U n=s->n[i];
        for(U j=0;j<n*k/64;j++) *dst++=((const Vec *)w)[j];
        w+=n*(k+1);
        k=n;
    }
}

static inline Vec dense_bias(Vec x,Vec bias,U relu)
{
    Vec t=Q6_Vhf_equals_Vqf16(Q6_Vqf16_vadd_VhfVhf(x,bias));
    return relu ? Q6_Vhf_vmax_VhfVhf(t,Q6_V_vzero()) : t;
}

// Limit each HMX load to 64 KiB, retaining the accumulator across loads.
extern void hmx_dot_chunks(const H *,const H *,H *,U,const U *,U);

static int dense_layers(const BhSparse *s,const H *w,const H *x,H *y,DenseLease *lease,U offset)
{
    U k=s->k, rows=lease->rows;
    H *a=lease->tiles,*b=lease->weights+offset;
    U *scale=(U *)(lease->weights-128);
    for(U i=0;i<64;i++) scale[i]=i<32?0x3c00U:0U;
    for(U i=0;i<s->layers;i++) {
        U n=s->n[i];
        H *dst=i+1==s->layers?y:lease->hidden;
        H *c=a+rows*k;
        pack_a(x,a,rows,k);
        U window=lease->streaming?512:n;
        for(U start=0;start<n;start+=window) {
            U count=n-start<window?n-start:window;
            if(lease->streaming) {
                const Vec *src=(const Vec *)(w+start*k);
                // Prefetch the next 16 KiB while HVX fills this VTCM slice.
                // A narrow final panel may contain just 64 vectors.
                U vectors=count*k/64;
                for(U base=0;base<vectors;base+=128) {
                    U next=base+128;
                    if(next<vectors) {
                        U lines=vectors-next<128?vectors-next:128;
                        Q6_l2fetch_AP((void *)(src+next),(128ull<<32)|(128ull<<16)|lines);
                    }
                    for(U j=base;j<next && j<vectors;j++) ((Vec *)b)[j]=src[j];
                }
            }
            for(U u=0;u<rows/32;u++) for(U v=0;v<count/32;v++) {
                H *tile=c+(u*n/32+start/32+v)*1024;
                if(k<=1024) hmx_dot(a+u*k*32,b+v*k*32,tile,k*64-1,scale);
                else hmx_dot_chunks(a+u*k*32,b+v*k*32,tile,65535,scale,k*64);
            }
        }
        w+=n*k;
        if(!lease->streaming) b+=n*k;
        // Fold bias and activation into tile unpacking. Waking three
        // workers for these 64 rows costs more than one vector pass.
        U relu=(s->relu>>i)&1;
        for(U row=0;row<rows;row+=2) for(U j=0;j<n;j+=64) {
            const H *tile=c+(row/32)*32*n+j*32+(row%32)*32;
            HVX_VectorPair pair=Q6_W_vdeal_VVR(*(const Vec *)(tile+1024),*(const Vec *)tile,-2);
            Vec bias=*(const Vec *)(w+j);
            *(Vec *)(dst+row*n+j)=dense_bias(Q6_V_lo_W(pair),bias,relu);
            *(Vec *)(dst+(row+1)*n+j)=dense_bias(Q6_V_hi_W(pair),bias,relu);
        }
        const BhDense *spec=(const BhDense *)s;
        if(((spec->silu|spec->gelu)>>i)&1) {
            // The next pack must wait until all HVX row ranges have completed.
            Job act={.d={.op=((spec->silu>>i)&1)?SILU:GELU,.m=rows,.n=1,.k=n},
                     .x=(B *)dst,.w=(const B *)w,.y=(B *)dst};
            if(shape(act.d,&act.z) || run_partitioned(&act)) return BAD;
        }
        w+=n;
        x=dst;
        k=n;
    }
    return 0;
}

static int project64(DenseLease *lease,const H *w,U index,const H *x,H *y)
{
    const BhDense single={.shape={.layers=1,.k=64,.n={64}}};
    return dense_layers(&single.shape,w+index*(4096+64),x,y,lease,index*4096);
}

static int block_rows(U op,const H *x,const H *w,H *y,float param)
{
    Job job={.d={.op=op,.m=32,.n=1,.k=64,.a=param},
             .x=(B *)x,.w=(B *)w,.y=(B *)y};
    // A row is one vector. Avoid worker wakeups for simple binary ops.
    if(shape(job.d,&job.z)) return BAD;
    if(op==ADD || op==MUL) return run(job,0,1,g_scratch[0]);
    return run_partitioned(&job);
}

// Compute softmax(Q K^T / 8) V. Q and K can be reused once packed.
// Padding the 32 logits with -Inf lets HVX process one vector per row.
static int attention32(DenseLease *lease,H *q,H *k,const H *v,H *tmp)
{
    H *a=lease->tiles,*b=a+2048,*c=lease->hidden;
    U *scale=(U *)(lease->weights-128);
    pack_a(q,a,32,64);
    pack_b(k,b,(Vec *)c,32,64);
    hmx_dot(a,b,c,4095,scale);
    Vec mask=Q6_Vh_vsplat_R(0xfc00);
    Vec factor=Q6_Vh_vsplat_R(0x3000);
    for(U i=0;i<16;i++) {
        Vec logits=((Vec *)c)[i];
        HVX_VectorPair scaled=Q6_Wqf32_vmpy_VhfVhf(logits,factor);
        Vec halves=Q6_Vhf_equals_Wqf32(scaled);
        HVX_VectorPair rows=Q6_W_vdeal_VVR(mask,halves,-2);
        ((Vec *)q)[2*i]=Q6_V_lo_W(rows);
        ((Vec *)q)[2*i+1]=Q6_V_hi_W(rows);
    }
    if(block_rows(SM,q,k,k,0)) return BAD;
    pack_a(k,a,32,64);
    // Activation packing interleaves pairs of V rows, exactly the B
    // layout for a transposed operand. Only the first 32 P columns count.
    pack_a(v,b,32,64);
    for(U j=0;j<2;j++) hmx_dot(a,b+j*1024,c+j*1024,2047,scale);
    unpack_tiles(c,tmp,32,64,64);
    return 0;
}

static int dense_run(const BhSparse *s,const H *w,const H *x,H *y,DenseLease *lease)
{
    const BhDense *d=(const BhDense *)s;
    if(d->kind!=BH_PRENORM) return dense_layers(s,w,x,y,lease,0);
    // The normalized input slot becomes scratch after the Q/K/V projections.
    H *z=lease->hidden,*q=z+2048,*k=q+2048,*v=k+2048,*tmp=v+2048,*affine=tmp+2048;
    for(U j=0;j<64;j++) { affine[j]=1; affine[j+64]=0; }
    if(block_rows(LN,x,affine,z,d->ln_eps) ||
       project64(lease,w,0,z,q) || project64(lease,w,1,z,k) || project64(lease,w,2,z,v) ||
       attention32(lease,q,k,v,tmp) || project64(lease,w,3,tmp,q) ||
       block_rows(ADD,x,q,tmp,0) || block_rows(RMS,tmp,affine,z,d->rms_eps) ||
       project64(lease,w,4,z,q) || project64(lease,w,5,z,k) ||
       block_rows(SILU,q,affine,v,0) || block_rows(MUL,v,k,z,0) ||
       project64(lease,w,6,z,q) || block_rows(ADD,tmp,q,z,0) ||
       project64(lease,w,7,z,y)) return BAD;
    return 0;
}
