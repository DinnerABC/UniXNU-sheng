/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Qualcomm Hexagon CDSP FastRPC & SMMU layer (UniXNU generic)
 * Shared Kernel <-> Userspace ABI for QcomCdsp (Hexagon HTP v73 NPU FastRPC).
 *
 * Used by both QcomCdspService.cpp (IOUserClient) and userspace libcdsprpc.dylib /
 * cdsp-smoke via IOKit IOConnectCallStructMethod + IOConnectMapMemory64.
 */
#ifndef QCOM_CDSP_ABI_H
#define QCOM_CDSP_ABI_H

#include <stdint.h>

#define QCOM_CDSP_SERVICE_NAME     "QcomCdsp"
#define QCOM_CDSP_ABI_VERSION      1U
#define QCOM_CDSP_MAX_ARGS         16U
#define QCOM_CDSP_MAX_DSP_ATTRS    64U
#define QCOM_CDSP_MAX_INLINE_BYTES (64U * 1024U)
#define QCOM_CDSP_MAX_DMA_BYTES    (128U * 1024U * 1024U)

/* IOUserClient externalMethod selectors */
enum qcom_cdsp_selector {
	QCOM_CDSP_SEL_GET_STATUS    = 0U,
	QCOM_CDSP_SEL_INIT_ATTACH   = 1U,
	QCOM_CDSP_SEL_INIT_CREATE   = 2U,
	QCOM_CDSP_SEL_ALLOC_DMA     = 3U,
	QCOM_CDSP_SEL_FREE_DMA      = 4U,
	QCOM_CDSP_SEL_INVOKE        = 5U,
	QCOM_CDSP_SEL_GET_DSP_INFO  = 6U,
	QCOM_CDSP_SEL_MEM_MAP       = 7U,
	QCOM_CDSP_SEL_MEM_UNMAP     = 8U,
	QCOM_CDSP_SEL_IMPORT_INPUT  = 9U,
	QCOM_CDSP_SEL_LISTENER_START = 12U,
	QCOM_CDSP_SEL_DIRECT_PLAN = 13U,
	QCOM_CDSP_SEL_BIND_NATIVE_ANE = 14U,
};

/* Protection Domain types matching Qualcomm FastRPC */
#define QCOM_CDSP_PD_ROOT          0U
#define QCOM_CDSP_PD_USER          1U
#define QCOM_CDSP_PD_SENSORS       2U

/* Init attrs matching Linux uapi/misc/fastrpc.h */
#define QCOM_FASTRPC_MODE_UNSIGNED_MODULE (1U << 3) /* 8 */

/* Buffer descriptor flags inside qcom_cdsp_invoke_req */
#define QCOM_CDSP_ARG_INLINE       0U /* copy from/to user VA via copyin/copyout */
#define QCOM_CDSP_ARG_DMA_HANDLE   1U /* zero-copy pre-mapped SMMU DMA handle */

struct qcom_cdsp_status_out {
	uint32_t abi_version;
	uint32_t ready;
	uint32_t stage;
	int32_t  last_err;
	uint32_t cb_reg;
	uint32_t cb_bank;
	uint32_t smmu_gfsr;
	uint32_t smmu_cbfsr;
	uint32_t glink_up;
	uint32_t invoke_ok;
	uint32_t invoke_err;
	uint32_t attrs_valid;
	uint32_t dsp_attrs[QCOM_CDSP_MAX_DSP_ATTRS];
};

struct qcom_cdsp_attach_req {
	uint32_t pd;          /* QCOM_CDSP_PD_ROOT (0) or QCOM_CDSP_PD_USER (1) */
	uint32_t attrs;       /* 0 or QCOM_FASTRPC_MODE_UNSIGNED_MODULE (8) */
	uint32_t file_handle; /* optional DMA handle holding fastrpc_shell_unsigned_3 */
	uint32_t file_size;
	uint32_t file_offset;
	uint32_t reserved;
};

struct qcom_cdsp_attach_out {
	int32_t  dsp_retval;
	int32_t  client_id;
	uint32_t pd;
	uint32_t reserved;
};

struct qcom_cdsp_alloc_dma_req {
	uint64_t size;
	uint32_t flags;
	uint32_t reserved;
};

/* Complete native pages from the calling task, immutable until FREE_DMA. */
struct qcom_cdsp_import_input_req {
	uint64_t address;
	uint64_t size;
};

struct qcom_cdsp_alloc_dma_out {
	uint32_t handle;      /* pass as memory type to IOConnectMapMemory64() */
	uint32_t iova;        /* 32-bit SMMU IOVA */
	uint64_t dsp_addr;    /* ((uint64_t)cb_reg << 32) | iova */
	uint64_t size;        /* actual 4 KiB-aligned size */
};

struct qcom_cdsp_free_dma_req {
	uint32_t handle;
	uint32_t reserved;
};

struct qcom_cdsp_arg_desc {
	uint64_t ptr;         /* user VA (for INLINE) or byte offset (for DMA_HANDLE) */
	uint32_t len;         /* byte length */
	uint32_t flags;       /* QCOM_CDSP_ARG_INLINE or QCOM_CDSP_ARG_DMA_HANDLE */
	uint32_t dma_handle;  /* handle from ALLOC_DMA when flags == DMA_HANDLE */
	uint32_t reserved;
};

struct qcom_cdsp_invoke_req {
	uint32_t handle;      /* FastRPC target handle (0=remotectl, 2=dsp_utils, etc.) */
	uint32_t sc;          /* REMOTE_SCALARS_MAKEX(method, nin, nout) */
	uint32_t nbufs;       /* must equal nin + nout (<= QCOM_CDSP_MAX_ARGS) */
	uint32_t timeout_ms;  /* 0 = default 5000 ms */
	struct qcom_cdsp_arg_desc args[QCOM_CDSP_MAX_ARGS];
};

struct qcom_cdsp_invoke_out {
	int32_t  dsp_retval;
	int32_t  transport_rc;
};

struct qcom_cdsp_dsp_info_out {
	int32_t  dsp_retval;
	uint32_t count;
	uint32_t attrs[QCOM_CDSP_MAX_DSP_ATTRS];
};

struct qcom_cdsp_mem_map_req {
	uint32_t dma_handle;
	uint32_t flags;
	uint64_t offset;
	uint64_t length;
	uint64_t vaddr_in;    /* 0 for MAP; returned raddr for UNMAP */
};

struct qcom_cdsp_mem_map_out {
	int32_t  dsp_retval;
	uint32_t reserved;
	uint64_t vaddr_out;
};

struct qcom_cdsp_image {
	uint64_t ptr;
	uint32_t len;
	uint32_t reserved;
};

struct qcom_cdsp_listener_req {
	struct qcom_cdsp_image skel;
	struct qcom_cdsp_image ggml;
};

struct qcom_cdsp_listener_out {
	int32_t  dsp_retval;
	uint32_t handle;
};

#endif /* QCOM_CDSP_ABI_H */
