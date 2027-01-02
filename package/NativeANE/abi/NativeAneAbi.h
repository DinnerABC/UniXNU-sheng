#pragma once
#include "NativeAnePlan.h"
enum { NA_LOAD=0, NA_RUN=1, NA_RELEASE=2, NA_EVALUATE=0x13 };
// LOAD structureInput = NaPlan followed by exact weight bytes. Reply = opaque token.
// Slots hold task-owned surface port names. Scratch/weights must be zero.
typedef struct {
    uint64_t token, cookie;
    uint32_t port[NA_MAX];
} NaRun;
typedef struct { uint64_t cookie; int32_t status; uint32_t reserved; } NaDone;
#if defined(__cplusplus)
#define NA_ASSERT static_assert
#else
#define NA_ASSERT _Static_assert
#endif
NA_ASSERT(sizeof(NaPlan)==5136 && sizeof(NaNode)==80,"plan layout");
NA_ASSERT(sizeof(NaRun)==272 && sizeof(NaDone)==16,"request layout");
