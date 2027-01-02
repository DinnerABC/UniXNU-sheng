#pragma once
#include "../abi/NativeAneAbi.h"
// Private kernel objects only. One serialized workloop per client.
// pin() resolves names in the retained owner task, checks access, layout,
// exclusive backing and pins through completion. No ID-based global lookup.
typedef struct { uint64_t lease, backing, iova, span; } NaMap;
typedef struct {
    void *ctx;
    uint64_t base,end; // exclusive, dedicated SMMU domain
    int (*pin)(void *,uint32_t index,uint32_t port,const NaNode *,NaMap *);
    void (*drop)(void *,uint64_t lease);
    // Return only after DMA fence (including timeout/reset) and cache sync.
    int (*invoke)(void *,const NaPlan *,const NaMap *);
} NaCdsp;
typedef struct { uint64_t cookie; NaMap map[NA_MAX]; } NaJob;
typedef struct {
    uint64_t loaded, evaluate, rejected, invoked, completed, failed;
    NaPlan plan;
    uint64_t token;
    NaCdsp cdsp;
    NaJob jobs[4];
    uint32_t head,count;
} NaQueue;
#ifdef __cplusplus
extern "C" {
#endif
int na_load(NaQueue *,const NaPlan *,uint32_t,uint32_t,uint64_t,NaCdsp);
int na_submit(NaQueue *,const NaRun *);
int na_step(NaQueue *,NaDone *,int cancel);
int na_sync(NaQueue *,const NaRun *,NaDone *);
int na_dispatch13(NaQueue *,const void *,uint32_t,void *,uint32_t,
                  uint32_t (*resolve)(void *,uint32_t,int));
int na_eval13(NaQueue *,const void *,uint32_t,NaRun *,uint32_t (*resolve)(void *,uint32_t,int));
#ifdef __cplusplus
}
#endif
