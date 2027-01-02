#pragma once
#include <stdint.h>
#define NA_MAGIC 0x31454e41u
#define NA_VERSION 1
#define NA_MAX 64
#define NA_LIMIT (256u<<20)
enum NaOp {
    NA_INPUT, NA_WEIGHT, NA_CONV, NA_DECONV, NA_MM, NA_LINEAR,
    NA_LAYER, NA_RMS, NA_BATCH, NA_INSTANCE, NA_SOFTMAX, NA_SDPA,
    NA_RELU, NA_GELU, NA_SILU, NA_MAXPOOL, NA_AVGPOOL, NA_RESIZE,
    NA_COPY, NA_ADD, NA_MUL, NA_TRANSPOSE
};
// LE. Tensor ID = index+1, zero = absent. NCHW, leading unit axes.
// p: stride, dilation, symmetric pad, groups, kernel, transpose flags.
// param: binary32 bits (epsilon or symmetric int8 weight scale).
typedef struct {
    uint32_t op, d[4], src[5], p[6], param, offset, i8, output;
} NaNode;
typedef struct {
    uint32_t magic, version, count, weights;
    NaNode node[NA_MAX];
} NaPlan;
static inline uint32_t na_bytes(const NaNode *n) {
    return n->d[0]*n->d[1]*n->d[2]*n->d[3]*(n->i8?1u:2u);
}
#ifdef __cplusplus
extern "C" {
#endif
int na_validate(const NaPlan *, uint32_t size, uint32_t weights);
#ifdef __cplusplus
}
#endif
