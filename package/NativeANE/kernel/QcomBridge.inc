// Include inside QcomCdspPas.cpp after cdspInvokeRaw and CdspSession definitions.
// Dedicated session held exclusively through map, invoke and fence.
#include "Direct.h"
#include "Platform.h"
bool naTransportReady(NaTransport transport){
    auto s=static_cast<CdspSession *>(transport.session);
    auto rt=__atomic_load_n(&gCdsp,__ATOMIC_ACQUIRE);
    if(!rt||!rt->lock||!s||transport.handle<=2||
       transport.handle==BALDUR_FRPC_HDL_REMOTECTL1)return false;
    IOLockLock(rt->lock);
    bool ok=s->attached && s->pd==BALDUR_CDSP_PD_USER && rt->mmuInited &&
        !rt->mmu.sync_failed && !rt->dmaDrains && rt->attrsValid &&
        (rt->dspAttrs[6]&255)==0x73;
    IOLockUnlock(rt->lock);
    return ok;
}
static int naQcomRaw(void *opaque,uint32_t sc,const NaPlan *p,const NaDma *dma,unsigned count){
    auto link=static_cast<NaTransport *>(opaque);
    auto s=static_cast<CdspSession *>(link->session);
    auto rt=__atomic_load_n(&gCdsp,__ATOMIC_ACQUIRE);
    if(!s||!rt||!s->attached||s->pd!=BALDUR_CDSP_PD_USER||
       link->handle<=2||link->handle==BALDUR_FRPC_HDL_REMOTECTL1||
       !rt->attrsValid||(rt->dspAttrs[6]&255)!=0x73||count>=BALDUR_FRPC_MAX_BUFS)return -EINVAL;
    baldur_cdsp_karg args[BALDUR_FRPC_MAX_BUFS]={};
    args[0].ptr=const_cast<NaPlan *>(p);
    args[0].len=sizeof(*p);
    for(unsigned i=0;i<count;i++){
        auto &a=args[i+1];
        a.is_dma=true;a.len=dma[i].len;
        a.dma_iova=dma[i].iova;a.dma_span=dma[i].span;
    }
    int32_t rv=-1;
    int rc=cdspInvokeRaw(rt,s->pd,s->clientId,link->handle,sc,args,count+1,5000,&rv);
    return rc?rc:rv;
}
// md must already be pinned, exclusively owned, page isolated and cache-clean.
// Caller serializes against dmaDrains and quarantines md on sync failure.
static uint32_t naMapLocked(CdspRuntime *rt,IOMemoryDescriptor *md,uint32_t span,
                            uint64_t *frames,uint8_t *seen,bool writable){
    if(!md||!span||(span&4095)||span>NA_LIMIT||span>md->getLength()||
       !frames||!seen||!rt->mmuInited||rt->dmaDrains||rt->mmu.sync_failed)return 0;
    for(unsigned i=0;i<span/4096;i++){
        IOByteCount len=0;
        uint64_t pa=md->getPhysicalSegment(i*4096,&len,kIOMemoryMapperNone);
        if(!pa||len<4096||(pa&4095)||pa>=(1ull<<36))return 0;
        // Distinct IOSurface IDs may share physical pages. Reject aliases
        // before exposing the second mapping to the DSP.
        uint64_t frame=pa>>12;
        uint8_t mask=static_cast<uint8_t>(1U<<(frame&7));
        if(seen[frame>>3]&mask)return 0;
        seen[frame>>3]|=mask;
        frames[i]=pa;
    }
    return writable?baldur_cdsp_mmu_map_pages(&rt->mmu,frames,span/4096):
                    baldur_cdsp_mmu_map_input(&rt->mmu,frames,span/4096);
}
// acquire returns a retained descriptor for the exact, exclusive surface slice,
// a read-only cached weight or per-job private scratch. No global ID fallback.
static int naPin(void *opaque,unsigned index,unsigned port,const NaNode *n,NaMap *m){
    auto provider=static_cast<NaProvider *>(opaque);
    auto s=static_cast<CdspSession *>(provider->transport.session);
    auto rt=__atomic_load_n(&gCdsp,__ATOMIC_ACQUIRE);
    if(!rt||!s||!s->attached||s->pd!=BALDUR_CDSP_PD_USER)return -ENXIO;
    bool wr=n->op>NA_WEIGHT;
    IODirection dir=wr?kIODirectionInOut:kIODirectionOut;
    unsigned span=(na_bytes(n)+4095U)&~4095U;
    auto md=provider->acquire(provider->owner,index,port,n,&m->backing);
    if(!md)return -EINVAL;
    if(!m->backing||md->getLength()<span||md->prepare(dir)!=kIOReturnSuccess){
        md->release();return -EINVAL;
    }
    size_t bytes=span/4096*sizeof(uint64_t);
    auto frames=static_cast<uint64_t *>(IOMallocData(bytes));
    if(frames&&md->performOperation(kIOMemoryIncoherentIOFlush,0,span)==kIOReturnSuccess){
        IOLockLock(rt->lock);
        for(auto &entry:s->dmas){
            if(entry.used)continue;
            if(rt->mmu.sync_failed||rt->heldCount>=BALDUR_CDSP_MMU_MAX_MAPS)break;
            uint32_t addr=naMapLocked(rt,md,span,frames,provider->seen,wr);
            if(rt->mmu.sync_failed){
                rt->held[rt->heldCount++]=md;
                md=nullptr;
            }else if(addr){
                uint32_t id;
                do {id=__atomic_fetch_add(&rt->nextDmaHandle,1U,__ATOMIC_RELAXED);}while(!id);
                entry={true,id,addr,span,md,!wr};
                m->lease=id;m->iova=addr;m->span=span;
                md=nullptr;
            }
            break;
        }
        IOLockUnlock(rt->lock);
    }
    if(frames)IOFreeData(frames,bytes);
    if(md){md->complete(dir);md->release();}
    return m->lease?0:-EIO;
}
static void naDrop(void *opaque,uint64_t lease){
    auto s=static_cast<NaProvider *>(opaque)->transport.session;
    (void)baldur_cdsp_session_free_dma(s,static_cast<uint32_t>(lease));
}
static int naInvoke(void *opaque,const NaPlan *p,const NaMap *m){
    auto &link=static_cast<NaProvider *>(opaque)->transport;
    int rc=na_rpc(&link,naQcomRaw,p,m);
    if(rc)return rc;
    // Exclusive session, no concurrent free. Invalidate before publishing completion.
    for(unsigned i=0;i<p->count;i++)if(p->node[i].op>NA_WEIGHT){
        bool found=false;
        for(auto &e:static_cast<CdspSession *>(link.session)->dmas)if(e.used&&e.handle==m[i].lease){
            if(e.desc->performOperation(kIOMemoryIncoherentIOFlush,0,e.size)!=kIOReturnSuccess)return -EIO;
            found=true;break;
        }
        if(!found)return -EIO;
    }
    return 0;
}
NaCdsp naBackend(NaProvider *p){
    return {p,0x60200000ull,0xe0000000ull,naPin,naDrop,naInvoke};
}
