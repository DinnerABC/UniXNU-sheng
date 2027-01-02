#pragma once
#include "NativeANE.h"
#ifdef __cplusplus
extern "C" {
#endif
// Method 1: inline plan, inputs and weights, then writable tensors.
// Within each group buffers follow SSA order. No host VA on the wire.
typedef struct {uint32_t iova,span,len;} NaDma;
typedef int (*NaRaw)(void *,uint32_t,const NaPlan *,const NaDma *,unsigned);
int na_rpc(void *,NaRaw,const NaPlan *,const NaMap *);
#ifdef __cplusplus
}
#endif
