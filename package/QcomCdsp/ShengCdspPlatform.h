/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Xiaomi Pad 6S Pro (sheng, SM8550 / Kailua) platform shim for QcomCdsp
 * (Hexagon HTP v73 Compute DSP / NPU).
 *
 * Maps QcomCdspPas.cpp onto sheng's verified SM8550 hardware constants and
 * shared kernel primitives (ShengAdsp.h, ShengScm.h, AppsSmmuLock.h,
 * AdspFirmware.c, QcomMdt.h, QcomSmem.h, QcomSmp2p.h, QcomGlink.h).
 */
#ifndef SHENG_CDSP_PLATFORM_H
#define SHENG_CDSP_PLATFORM_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/errno.h>

#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>

#include "AppsSmmuLock.h"

#ifdef __cplusplus
extern "C" {
#endif

#include "QcomGlink.h"
#include "QcomMdt.h"
#include "QcomScm.h"
#include "QcomSmem.h"
#include "QcomSmp2p.h"
#include "ShengAdsp.h"
#include "ShengScm.h"

int  sheng_fw_open(const char *path, void **handle, uint64_t *size);
int  sheng_fw_read(void *handle, uint64_t offset, void *to, size_t length);
void sheng_fw_close(void *handle);

/* ---- Verified SM8550 (Kailua) CDSP hardware constants ---- */
/* Linux sm8550.dtsi + qcom_q6v5_pas.c + uefi-sheng MemoryMapLib.c */
#define QCOM_SMEM_PA              0x81D00000ULL
#define QCOM_SMEM_SIZE            0x00200000ULL
#define QCOM_TCSR_MUTEX3_PA       (0x01F40000ULL + 3ULL * 0x1000ULL)
#define QCOM_APPS_SMMU_PA         0x15000000ULL
#define QCOM_APPS_SMMU_SIZE       0x00100000ULL

#define QCOM_CDSP_DTB_PAS_ID      37U             /* 0x25 */
#define QCOM_CDSP_DTB_PA          0x9E900000ULL   /* q6-cdsp-dtb-region */
#define QCOM_CDSP_DTB_SIZE        0x00080000ULL   /* 512 KiB */

#define QCOM_CDSP_PAS_ID          18U
#define QCOM_CDSP_PA              0x9C900000ULL   /* cdsp-region */
#define QCOM_CDSP_SIZE            0x02000000ULL   /* 32 MiB */

#define QCOM_CDSP_SMEM_PID        5U
#define QCOM_CDSP_SMP2P_IN_ITEM   94U
#define QCOM_CDSP_SMP2P_OUT_ITEM  432U
#define QCOM_CDSP_GLINK_DESC_ITEM 478U
#define QCOM_CDSP_GLINK_TX_ITEM   479U
#define QCOM_CDSP_GLINK_RX_ITEM   480U
#define QCOM_CDSP_CRASH_SMEM_ITEM 601U

/* SM8550 compute-cb@1 (reg=1, dma-coherent): 3 Apps SMMU SIDs */
#define QCOM_CDSP_CB1_REG         1U
#define QCOM_CDSP_CB1_SID_COUNT   3U
#define QCOM_CDSP_CB1_SID0        0x1961U
#define QCOM_CDSP_CB1_MASK0       0x0000U
#define QCOM_CDSP_CB1_SID1        0x0C01U
#define QCOM_CDSP_CB1_MASK1       0x0020U
#define QCOM_CDSP_CB1_SID2        0x19C1U
#define QCOM_CDSP_CB1_MASK2       0x0010U

/* ARM SMMU-500 Stage-1 register constants */
#define QCOM_DPU_SMMU_CBA2R_VA64      1U
#define QCOM_DPU_SMMU_CBAR_S1_BYP     ((1U << 16) | (0xFU << 12) | (3U << 8))
#define QCOM_DPU_SMMU_SCTLR_ON        ((1U << 12) | (1U << 5) | (1U << 2) | (1U << 1) | (1U << 0))
#define QCOM_DPU_SMMU_TCR_64GB        ((2U << 30) | (1U << 23) | (2U << 12) | 28U)
#define QCOM_DPU_SMMU_TCR2_PA(oas)    (((uint32_t)(oas) & 7U) | (1U << 4) | (7U << 15))
#define QCOM_DPU_SMMU_MAIR0           (0x44U | (0xFFU << 8) | (0x04U << 16) | (0xF4U << 24))

#define qcom_cdsp_log(...) IOLog(__VA_ARGS__)

/* ---- Shared IPCC / AOSS QMP / RPMh wrappers ---- */
static inline int qcom_ipcc_register(uint32_t client, uint32_t signal,
                                       ShengIpccHandler handler, void *ctx)
{
    return sheng_ipcc_register(client, signal, handler, ctx);
}

static inline int qcom_ipcc_send(uint32_t client, uint32_t signal)
{
    return sheng_ipcc_send(client, signal);
}

static inline void qcom_ipcc_get_stats(uint32_t *irqs, uint32_t *unhandled, uint32_t *storms)
{
    sheng_ipcc_get_stats(irqs, unhandled, storms);
}

static inline int qcom_aoss_qmp_send_msg(const char *msg, uint32_t timeout_ms)
{
    return sheng_aoss_qmp_send(msg, timeout_ms);
}

static inline int qcom_rpmh_vote_cdsp_proxy(bool enable)
{
    return sheng_cdsp_proxy_vote(enable ? 1 : 0);
}

static inline uint32_t qcom_adsp_boot_state(void)
{
    return sheng_adsp_boot_state();
}

/* ---- Apps SMMU lock & bank picker (coexists with UFS/USB/ADSP/DPU/Iris) ---- */
static inline int qcom_apps_smmu_lock(void)
{
    if (!sm8550_apps_smmu_lock || !sm8550_apps_smmu_unlock) return -ENODEV;
    return sm8550_apps_smmu_lock() ? 0 : -EBUSY;
}

static inline void qcom_apps_smmu_unlock(void)
{
    if (sm8550_apps_smmu_unlock) sm8550_apps_smmu_unlock();
}

/* Pick the highest context bank not referenced by any valid SMR/S2CR, not
 * currently enabled (SCTLR.M == 0), and keeping the last bank free for
 * SmmuBypass.h's shared bypass bank. */
static inline uint32_t qcom_dpu_pick_free_bank(const uint32_t *smrs, const uint32_t *s2crs,
                                                 uint32_t nsmr, const uint32_t *cb_sctlr,
                                                 uint32_t ncb)
{
    if (!smrs || !s2crs || !cb_sctlr || ncb < 2U) return ncb;
    uint32_t limit = ncb - 1U; /* reserve last bank for SmmuBypass.h */
    for (uint32_t b = limit; b > 0U; --b) {
        const uint32_t bank = b - 1U;
        if (cb_sctlr[bank] & 1U) continue;
        bool referenced = false;
        for (uint32_t i = 0U; i < nsmr; ++i) {
            if ((smrs[i] >> 31) == 0U) continue;
            const uint32_t type = (s2crs[i] >> 16) & 3U;
            if (type == 0U && (s2crs[i] & 0xFFU) == bank) {
                referenced = true;
                break;
            }
        }
        if (!referenced) return bank;
    }
    return ncb;
}

/* ---- QcomMdt carveout validation helper ---- */
static inline int qcom_mdt_validate_region(const QcomMdtImage *image,
                                           uint64_t region_base, uint64_t region_size)
{
    if (!image || image->count == 0U) return QcomMdtNoSegments;
    for (uint32_t i = 0U; i < image->count; ++i) {
        if (!image->segment[i].load) continue;
        uint64_t off = 0ULL;
        const int rc = qcom_mdt_place(image, i, region_base, region_size, &off);
        if (rc != QcomMdtOk) return rc;
    }
    return QcomMdtOk;
}

/* ---- Yielding PAS SCM calls serialized by sheng_scm_lock() ---- */
typedef enum {
    QcomPasScmOk = 0,
    QcomPasScmErr = -1,
} QcomPasScmStatus;

typedef struct {
    int64_t  x0;
    uint64_t x1;
    uint32_t calls;
    uint32_t waitq;
} QcomPasSmcResult;

typedef struct {
    IOLock *lock;
} QcomPasScm;

static inline void qcom_pas_scm_init(QcomPasScm *scm, IOLock *lock)
{
    if (scm) scm->lock = lock;
}

static inline QcomPasScmStatus sheng_pas_smc_call(uint32_t command, uint32_t arginfo,
                                                    uint64_t a, uint64_t b, uint64_t c,
                                                    QcomPasSmcResult *out)
{
    QcomPasSmcResult res = { -1, 0ULL, 0U, 0U };
    for (unsigned busy = 0U; busy < 20U; ++busy) {
        uint64_t function = qcom_scm_fn(QCOM_SCM_SVC_PIL, command);
        uint64_t session = 0ULL;
        unsigned resumes = 0U;
        sheng_scm_lock();
        for (;;) {
            register uint64_t x0 __asm__("x0") = function;
            register uint64_t x1 __asm__("x1") = arginfo;
            register uint64_t x2 __asm__("x2") = a;
            register uint64_t x3 __asm__("x3") = b;
            register uint64_t x4 __asm__("x4") = c;
            register uint64_t x5 __asm__("x5") = 0ULL;
            register uint64_t x6 __asm__("x6") = session;
            register uint64_t x7 __asm__("x7") = 0ULL;
            __asm__ volatile("smc #0"
                             : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3),
                               "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
                             :
                             : "x8", "x9", "x10", "x11", "x12", "x13",
                               "x14", "x15", "x16", "x17", "memory");
            res.x0 = (int64_t)x0;
            res.x1 = x1;
            res.calls++;
            if ((int64_t)x0 != QCOM_SCM_INTERRUPTED || ++resumes > 100000U) break;
            function = QCOM_SCM_INTERRUPTED;
            session = x6;
            res.waitq++;
        }
        sheng_scm_unlock();
        if (res.x0 != QCOM_SCM_V2_EBUSY) break;
        IOSleep(30);
    }
    if (out) *out = res;
    return (res.x0 == 0 && res.x1 == 0ULL) ? QcomPasScmOk : QcomPasScmErr;
}

static inline QcomPasScmStatus qcom_pas_init_image(QcomPasScm *scm, uint32_t pasId,
                                                       uint64_t metaPa, QcomPasSmcResult *res)
{
    (void)scm;
    return sheng_pas_smc_call(QCOM_SCM_PAS_INIT_IMAGE, qcom_scm_args(2, 0, 2, 0),
                              pasId, metaPa, 0ULL, res);
}

static inline QcomPasScmStatus qcom_pas_mem_setup(QcomPasScm *scm, uint32_t pasId,
                                                      uint64_t base, uint64_t span,
                                                      QcomPasSmcResult *res)
{
    (void)scm;
    return sheng_pas_smc_call(QCOM_SCM_PAS_MEM_SETUP, qcom_scm_args(3, 0, 0, 0),
                              pasId, base, span, res);
}

static inline QcomPasScmStatus qcom_pas_auth_and_reset(QcomPasScm *scm, uint32_t pasId,
                                                           QcomPasSmcResult *res)
{
    (void)scm;
    return sheng_pas_smc_call(QCOM_SCM_PAS_AUTH_AND_RESET, qcom_scm_args(1, 0, 0, 0),
                              pasId, 0ULL, 0ULL, res);
}

/* Fallback shell loaders (userspace libcdsprpc.dylib normally uploads fastrpc_shell_unsigned_3). */
static inline int qcom_ufs_read_dsp_fw(const char *path, uint8_t **buf, size_t *len)
{
    (void)path;
    if (buf) *buf = NULL;
    if (len) *len = 0U;
    return -ENOENT;
}

static inline int qcom_ufs_read_vendor_fw(const char *path, uint8_t **buf, size_t *len)
{
    (void)path;
    if (buf) *buf = NULL;
    if (len) *len = 0U;
    return -ENOENT;
}

#ifdef __cplusplus
}
#endif

#endif /* SHENG_CDSP_PLATFORM_H */
