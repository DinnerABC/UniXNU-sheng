#pragma once
#include "../abi/NativeAnePlan.h"
typedef _Float16 Half;
typedef struct { void *data; uint32_t bytes; } NaBuffer;
typedef int (*NaTile)(const NaNode *,const NaNode *,Half *,const Half **);
// Called by the DSP stub after mapping RPC buffers to local addresses.
int na_execute(const NaPlan *,NaBuffer *,unsigned,NaTile hmx,NaTile hvx);
int na_method1(const NaPlan *,unsigned,unsigned,NaBuffer *,unsigned,NaTile,NaTile);
