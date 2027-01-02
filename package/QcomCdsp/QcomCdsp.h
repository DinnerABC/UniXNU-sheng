/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Qualcomm Hexagon CDSP FastRPC & SMMU layer (UniXNU generic)
 * Hexagon HTP v73 Compute DSP (CDSP / NPU) Public Kernel API.
 */
#ifndef QCOM_CDSP_H
#define QCOM_CDSP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "QcomCdspAbi.h"

#ifdef __cplusplus
extern "C" {
#endif

void qcom_cdsp_start(void);
int  qcom_cdsp_ready(void);

/* Internal bridge between QcomCdspPas.cpp and QcomCdspService.cpp */
bool qcom_cdsp_service_publish(void);
int  qcom_cdsp_get_status(struct qcom_cdsp_status_out *out);
void *qcom_cdsp_session_open(void);
void  qcom_cdsp_session_close(void *sess);
int   qcom_cdsp_session_attach(void *sess, const struct qcom_cdsp_attach_req *req,
                                 struct qcom_cdsp_attach_out *out);
int   qcom_cdsp_session_create_pd(void *sess, const struct qcom_cdsp_attach_req *req,
                                    struct qcom_cdsp_attach_out *out);
int   qcom_cdsp_session_alloc_dma(void *sess, uint64_t size,
                                    struct qcom_cdsp_alloc_dma_out *out);
int   qcom_cdsp_session_import_input(void *sess, uint64_t address, uint64_t size,
                                       struct qcom_cdsp_alloc_dma_out *out);
int   qcom_cdsp_session_free_dma(void *sess, uint32_t handle);
void *qcom_cdsp_session_lookup_dma_desc(void *sess, uint32_t handle); /* returns retained IOBufferMemoryDescriptor* */
struct qcom_cdsp_karg;

int   qcom_cdsp_session_direct(void *sess, const struct qcom_cdsp_invoke_req *req,
                                 struct qcom_cdsp_invoke_out *out);
int   qcom_cdsp_session_invoke(void *sess, const struct qcom_cdsp_invoke_req *req,
                                 struct qcom_cdsp_invoke_out *out);
int   qcom_cdsp_session_get_dsp_info(void *sess, struct qcom_cdsp_dsp_info_out *out);
int   qcom_cdsp_session_mem_map(void *sess, const struct qcom_cdsp_mem_map_req *req,
                                  bool is_unmap, struct qcom_cdsp_mem_map_out *out);
int   qcom_cdsp_session_listener_start(void *sess,
                                         const struct qcom_cdsp_listener_req *req,
                                         struct qcom_cdsp_listener_out *out);

#ifdef __cplusplus
}
#endif

#endif /* QCOM_CDSP_H */
