// SPDX-License-Identifier: BSD-2-Clause-Patent
// Minimal cold-path daemon for NativeANE (Hexagon v73 CDSP + AppleVirtIONeuralEngineDevice).
// Hot-path inference (selector 0x13) executes 100% in-kernel via QcomCdsp SMMU/FastRPC.
#import <Foundation/Foundation.h>
#import <IOKit/IOKitLib.h>
#import <IOKit/IOCFSerialize.h>
#import <IOKit/IOCFUnserialize.h>
#include <mach/mach.h>
#include <signal.h>
#include <atomic>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <string>
#include <unordered_map>

#include "../abi/NativeAneAbi.h"
#include "../abi/NativeAnePlan.h"

// ---- QcomCdsp ABI subset (matches package/QcomCdsp/QcomCdspAbi.h) ----
#define QCOM_CDSP_SERVICE_NAME     "QcomCdsp"
#define QCOM_CDSP_PD_USER          1U
#define QCOM_FASTRPC_MODE_UNSIGNED (1U << 3)
#define QCOM_FRPC_HDL_REMOTECTL1   8U

enum {
    QCOM_CDSP_SEL_INIT_CREATE     = 2U,
    QCOM_CDSP_SEL_ALLOC_DMA       = 3U,
    QCOM_CDSP_SEL_INVOKE          = 5U,
    QCOM_CDSP_SEL_LISTENER_START  = 12U,
    QCOM_CDSP_SEL_BIND_NATIVE_ANE = 14U,
};

struct qcom_cdsp_alloc_dma_req {
    uint64_t size;
    uint32_t flags;
    uint32_t reserved;
};

struct qcom_cdsp_alloc_dma_out {
    uint32_t handle;
    uint32_t iova;
    uint64_t dsp_addr;
    uint64_t size;
};

struct qcom_cdsp_attach_req {
    uint32_t pd;
    uint32_t attrs;
    uint32_t file_handle;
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

struct qcom_cdsp_buf_desc {
    uint64_t ptr;
    uint32_t len;
    uint32_t flags;
    uint32_t dma_handle;
    uint32_t offset;
};

struct qcom_cdsp_invoke_req {
    uint32_t handle;
    uint32_t sc;
    uint32_t nbufs;
    uint32_t timeout_ms;
    struct qcom_cdsp_buf_desc args[16];
};

struct qcom_cdsp_invoke_out {
    int32_t  dsp_retval;
    int32_t  transport_rc;
};

struct qcom_cdsp_listener_img {
    uint64_t ptr;
    uint32_t len;
    uint32_t reserved;
};

struct qcom_cdsp_listener_req {
    struct qcom_cdsp_listener_img skel;
    struct qcom_cdsp_listener_img ggml;
};

struct qcom_cdsp_listener_out {
    int32_t  dsp_retval;
    uint32_t handle;
};

// ---- AppleVirtIONeuralEngineDevice ABI subset (matches NativeVirtAne.h) ----
#define NATIVE_ANE_SERVICE   "AppleVirtIONeuralEngineDevice"
#define BAN_CLIENT_DAEMON    1U
#define BAN_MEMORY_QUEUE     0U
#define BAN_SLOT_COUNT       8U
#define BAN_MAX_SCALARS      16U
#define BAN_INPUT_MAX        0x10000U
#define BAN_OUTPUT_MAX       0x1000U
#define BAN_SURF_CHUNK_MAX   (1024U * 1024U)

enum {
    BAN_DICTIONARY        = 0x10U,
    BAN_VALIDATE          = 0x11U,
    BAN_WAIT_REQ          = 0x100U,
    BAN_COMPLETE_REQ      = 0x101U,
    BAN_DAEMON_READY      = 0x102U,
    BAN_DAEMON_SURFACE_IO = 0x103U,
    BAN_SURF_QUERY        = 0U,
    BAN_SURF_READ         = 1U,
    BAN_SURF_WRITE        = 2U,
};

struct BanSlotMeta {
    uint32_t selector;
    uint32_t inScalarCount;
    uint32_t inStructSize;
    uint32_t outScalarCount;
    uint32_t outStructCap;
    uint32_t outStructSize;
    uint32_t clientPid;
    uint32_t reserved;
    uint64_t inScalars[BAN_MAX_SCALARS];
    uint64_t outScalars[BAN_MAX_SCALARS];
};

struct BanSharedSlot {
    struct BanSlotMeta meta;
    uint8_t pad[0x1000 - sizeof(struct BanSlotMeta)];
    uint8_t input[BAN_INPUT_MAX];
    uint8_t output[BAN_OUTPUT_MAX];
};

struct BanDaemonConfig {
    uint32_t interfaceVersion;
    uint32_t reserved;
    uint64_t boardType;
    uint64_t outputSurfaceSize;
    uint64_t capabilityMask;
    char     architecture[32];
    char     variant[12];
    uint32_t reserved2;
};

struct ValidateReq0x11 {
    uint64_t version;
    char     uuid[0x28];
    char     function[0x28];
    char     scratchPadPath[0x100];
    uint32_t outputIOSurfaceID;
    uint32_t fileIOSID[32];
    uint32_t pad_1dc;
    uint64_t outputIOSurfaceSize;
    uint64_t fileSizes[32];
    char     fileNames[32][0x28];
    uint32_t numFiles;
    uint32_t milTextIOSurfaceID;
    uint64_t milTextLength;
};
static_assert(sizeof(ValidateReq0x11) == 0x7f8, "ValidateReq0x11 size");

static volatile sig_atomic_t gStop = 0;
static void onSignal(int) { gStop = 1; }

static std::string findFile(const char *envKey, std::initializer_list<const char *> paths) {
    if (const char *e = getenv(envKey)) {
        if (e[0] && access(e, R_OK) == 0) return e;
    }
    for (const char *p : paths) {
        if (access(p, R_OK) == 0) return p;
    }
    return "";
}

static bool readFileBytes(const std::string &path, std::vector<uint8_t> &out) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0 || sz > 64 * 1024 * 1024) { fclose(f); return false; }
    fseek(f, 0, SEEK_SET);
    out.resize((size_t)sz);
    bool ok = fread(out.data(), 1, (size_t)sz, f) == (size_t)sz;
    fclose(f);
    return ok;
}

static bool writeFileBytes(const std::string &path, const uint8_t *data, size_t len) {
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = len == 0 || fwrite(data, 1, len, f) == len;
    fclose(f);
    return ok;
}

static bool surfRead(io_connect_t aneConn, uint64_t reqId, uint64_t slotIdx,
                     uint32_t iosid, uint64_t maxLen, std::vector<uint8_t> &out) {
    if (!iosid) return false;
    uint64_t qIn[6] = { reqId, slotIdx, iosid, BAN_SURF_QUERY, 0, 0 };
    uint64_t totalSize = 0;
    uint32_t outCnt = 1;
    if (IOConnectCallScalarMethod(aneConn, BAN_DAEMON_SURFACE_IO, qIn, 6, &totalSize, &outCnt) != KERN_SUCCESS)
        return false;
    uint64_t want = (maxLen > 0 && maxLen < totalSize) ? maxLen : totalSize;
    if (want == 0 || want > 32ULL * 1024ULL * 1024ULL) return false;
    out.resize((size_t)want);
    uint64_t off = 0;
    while (off < want) {
        uint64_t chunk = want - off;
        if (chunk > BAN_SURF_CHUNK_MAX) chunk = BAN_SURF_CHUNK_MAX;
        uint64_t rIn[6] = { reqId, slotIdx, iosid, BAN_SURF_READ, off, chunk };
        size_t outSz = (size_t)chunk;
        outCnt = 1;
        if (IOConnectCallMethod(aneConn, BAN_DAEMON_SURFACE_IO, rIn, 6, NULL, 0,
                                &totalSize, &outCnt, out.data() + off, &outSz) != KERN_SUCCESS)
            return false;
        off += chunk;
    }
    return true;
}

static bool surfWrite(io_connect_t aneConn, uint64_t reqId, uint64_t slotIdx,
                      uint32_t iosid, const uint8_t *data, size_t len) {
    if (!iosid || (!data && len > 0)) return false;
    uint64_t off = 0;
    while (off < len) {
        uint64_t chunk = len - off;
        if (chunk > BAN_SURF_CHUNK_MAX) chunk = BAN_SURF_CHUNK_MAX;
        uint64_t wIn[6] = { reqId, slotIdx, iosid, BAN_SURF_WRITE, off, chunk };
        uint64_t totalSize = 0;
        uint32_t outCnt = 1;
        if (IOConnectCallMethod(aneConn, BAN_DAEMON_SURFACE_IO, wIn, 6, data + off, (size_t)chunk,
                                &totalSize, &outCnt, NULL, NULL) != KERN_SUCCESS)
            return false;
        off += chunk;
    }
    return true;
}

static int runCompiler(const std::string &compilerPath,
                       const std::string &milPath,
                       const std::string &weightsPath,
                       const std::string &planPath,
                       const std::string &valPath,
                       uint64_t version) {
    @autoreleasepool {
        NSTask *task = [[NSTask alloc] init];
        task.executableURL = [NSURL fileURLWithPath:@"/usr/bin/python3"];
        NSMutableArray<NSString *> *args = [NSMutableArray arrayWithObjects:
            [NSString stringWithUTF8String:compilerPath.c_str()],
            [NSString stringWithUTF8String:milPath.c_str()],
            @"-o", [NSString stringWithUTF8String:planPath.c_str()], nil];
        if (!weightsPath.empty()) {
            [args addObject:@"--weights"];
            [args addObject:[NSString stringWithUTF8String:weightsPath.c_str()]];
        }
        if (!valPath.empty()) {
            [args addObject:@"--validation"];
            [args addObject:[NSString stringWithUTF8String:valPath.c_str()]];
            [args addObject:@"--version"];
            [args addObject:[NSString stringWithFormat:@"%llu", (unsigned long long)version]];
        }
        task.arguments = args;
        task.standardOutput = [NSFileHandle fileHandleWithNullDevice];
        task.standardError  = [NSFileHandle fileHandleWithNullDevice];
        NSError *err = nil;
        if (![task launchAndReturnError:&err]) return -1;
        [task waitUntilExit];
        return task.terminationStatus;
    }
}

static bool setupCdsp(const std::string &skelPath, io_connect_t &cdspConn, uint32_t &skelHandle) {
    std::vector<uint8_t> skelBytes;
    if (!readFileBytes(skelPath, skelBytes)) {
        fprintf(stderr, "native-aned: cannot read skel %s\n", skelPath.c_str());
        return false;
    }
    io_service_t svc = IO_OBJECT_NULL;
    for (int i = 0; i < 60 && !gStop; ++i) {
        svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(QCOM_CDSP_SERVICE_NAME));
        if (svc) break;
        usleep(500000);
    }
    if (!svc) {
        fprintf(stderr, "native-aned: QcomCdsp service not found\n");
        return false;
    }
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0, &cdspConn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "native-aned: QcomCdsp open failed 0x%x\n", kr);
        return false;
    }
    struct qcom_cdsp_attach_req areq = {};
    areq.pd    = QCOM_CDSP_PD_USER;
    areq.attrs = QCOM_FASTRPC_MODE_UNSIGNED;
    std::string shellPath = findFile("NATIVE_ANE_SHELL", {
        "/Library/UniXNU/fastrpc_shell_unsigned_3",
        "/usr/local/lib/hexagon/fastrpc_shell_unsigned_3",
        "/private/var/ngpu/bin/fastrpc_shell_unsigned_3",
    });
    std::vector<uint8_t> shellBytes;
    if (!shellPath.empty() && readFileBytes(shellPath, shellBytes)) {
        struct qcom_cdsp_alloc_dma_req dreq = { shellBytes.size(), 0U, 0U };
        struct qcom_cdsp_alloc_dma_out dout = {};
        size_t doutSz = sizeof(dout);
        if (IOConnectCallStructMethod(cdspConn, QCOM_CDSP_SEL_ALLOC_DMA, &dreq, sizeof(dreq), &dout, &doutSz) == KERN_SUCCESS && dout.handle) {
            mach_vm_address_t shAddr = 0;
            mach_vm_size_t shMapSz = 0;
            if (IOConnectMapMemory64(cdspConn, dout.handle, mach_task_self(), &shAddr, &shMapSz, kIOMapAnywhere) == KERN_SUCCESS && shAddr && shMapSz >= shellBytes.size()) {
                memcpy((void *)shAddr, shellBytes.data(), shellBytes.size());
                areq.file_handle = dout.handle;
                areq.file_size   = (uint32_t)shellBytes.size();
            }
        }
    }
    struct qcom_cdsp_attach_out aout = {};
    size_t aoutSz = sizeof(aout);
    kr = IOConnectCallStructMethod(cdspConn, QCOM_CDSP_SEL_INIT_CREATE, &areq, sizeof(areq), &aout, &aoutSz);
    if (kr != KERN_SUCCESS || aout.dsp_retval != 0 || aout.pd != QCOM_CDSP_PD_USER) {
        fprintf(stderr, "native-aned: INIT_CREATE failed kr=0x%x rv=%d cid=%d pd=%u shell=%s\n",
                kr, aout.dsp_retval, aout.client_id, aout.pd, shellPath.c_str());
        return false;
    }
    struct qcom_cdsp_listener_req lreq = {};
    lreq.skel.ptr = (uint64_t)(uintptr_t)skelBytes.data();
    lreq.skel.len = (uint32_t)skelBytes.size();
    struct qcom_cdsp_listener_out lout = {};
    size_t loutSz = sizeof(lout);
    kr = IOConnectCallStructMethod(cdspConn, QCOM_CDSP_SEL_LISTENER_START, &lreq, sizeof(lreq), &lout, &loutSz);
    if (kr != KERN_SUCCESS || lout.dsp_retval != 0) {
        fprintf(stderr, "native-aned: LISTENER_START failed kr=0x%x rv=%d\n", kr, lout.dsp_retval);
        return false;
    }
    const char *uri = "file:///libqcom_htp_skel.so?qcom_htp_skel_handle_invoke&_modver=1.0&_dom=cdsp";
    uint32_t uriLen = (uint32_t)strlen(uri) + 1U;
    uint32_t in0[2]  = { uriLen, 256U };
    uint32_t out0[2] = { 0U, 0U };
    char dlerr[256]  = {};
    struct qcom_cdsp_invoke_req ireq = {};
    ireq.nbufs      = 4U;
    ireq.timeout_ms = 5000U;
    ireq.args[0].ptr = (uint64_t)(uintptr_t)in0;   ireq.args[0].len = sizeof(in0);
    ireq.args[1].ptr = (uint64_t)(uintptr_t)uri;   ireq.args[1].len = uriLen;
    ireq.args[2].ptr = (uint64_t)(uintptr_t)out0;  ireq.args[2].len = sizeof(out0);
    ireq.args[3].ptr = (uint64_t)(uintptr_t)dlerr; ireq.args[3].len = sizeof(dlerr);
    struct qcom_cdsp_invoke_out iout = {};
    size_t ioutSz = sizeof(iout);
    const struct { uint32_t h; uint32_t sc; } tries[2] = {
        { 0U, 0x00020200U },
        { QCOM_FRPC_HDL_REMOTECTL1, 0x02020200U },
    };
    bool opened = false;
    for (int t = 0; t < 2; ++t) {
        out0[0] = out0[1] = 0U;
        memset(dlerr, 0, sizeof(dlerr));
        ireq.handle = tries[t].h;
        ireq.sc     = tries[t].sc;
        ioutSz      = sizeof(iout);
        kr = IOConnectCallStructMethod(cdspConn, QCOM_CDSP_SEL_INVOKE, &ireq, sizeof(ireq), &iout, &ioutSz);
        if (kr == KERN_SUCCESS && iout.transport_rc == 0 && iout.dsp_retval == 0 && out0[1] == 0 && out0[0] > 2U && out0[0] != 8U) {
            opened = true;
            break;
        }
    }
    if (!opened) {
        fprintf(stderr, "native-aned: remotectl open failed kr=0x%x trc=%d rv=%d out=(%u,%u) dlerr=%s\n",
                kr, iout.transport_rc, iout.dsp_retval, out0[0], out0[1], dlerr);
        return false;
    }
    skelHandle = out0[0];
    uint64_t bindArg = skelHandle;
    kr = IOConnectCallScalarMethod(cdspConn, QCOM_CDSP_SEL_BIND_NATIVE_ANE, &bindArg, 1, NULL, NULL);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "native-aned: BIND_NATIVE_ANE failed kr=0x%x\n", kr);
        return false;
    }
    fprintf(stderr, "native-aned: Hexagon v73 CDSP bound (skelHandle=%u, skel=%zuB)\n",
            skelHandle, skelBytes.size());
    return true;
}

static size_t serializeReply(NSDictionary *dict, uint8_t *dst, size_t cap) {
    CFDataRef data = IOCFSerialize((__bridge CFTypeRef)dict, kIOCFSerializeToBinary);
    if (!data) return 0;
    size_t len = (size_t)CFDataGetLength(data);
    if (8 + len > cap) { CFRelease(data); return 0; }
    uint64_t sz64 = len;
    memcpy(dst, &sz64, 8);
    memcpy(dst + 8, CFDataGetBytePtr(data), len);
    CFRelease(data);
    return 8 + len;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    signal(SIGTERM, onSignal);
    signal(SIGINT,  onSignal);

    std::string skelPath = findFile("NATIVE_ANE_SKEL", {
        "/private/var/ngpu/bin/libqcom_htp_skel.so",
        "/usr/local/libexec/native-ane/libqcom_htp_skel.so",
        "/tmp/libqcom_htp_skel.so",
    });
    std::string compilerPath = findFile("NATIVE_ANE_COMPILER", {
        "/private/var/ngpu/bin/native-ane-compiler",
        "/usr/local/libexec/native-ane/native-ane-compiler",
        "/tmp/native-ane-compiler",
    });
    if (skelPath.empty() || compilerPath.empty()) {
        fprintf(stderr, "native-aned: missing skel (%s) or compiler (%s)\n",
                skelPath.c_str(), compilerPath.c_str());
        return 1;
    }

    io_connect_t cdspConn = IO_OBJECT_NULL;
    uint32_t skelHandle = 0;
    bool cdspReady = setupCdsp(skelPath, cdspConn, skelHandle);
    if (!cdspReady) {
        fprintf(stderr, "native-aned: continuing in validate-only mode (CDSP not bound)\n");
    }

    io_service_t aneSvc = IO_OBJECT_NULL;
    for (int i = 0; i < 60 && !gStop; ++i) {
        aneSvc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(NATIVE_ANE_SERVICE));
        if (aneSvc) break;
        usleep(500000);
    }
    if (!aneSvc) {
        fprintf(stderr, "native-aned: %s not found\n", NATIVE_ANE_SERVICE);
        if (cdspConn) IOServiceClose(cdspConn);
        return 2;
    }
    io_connect_t aneConn = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceOpen(aneSvc, mach_task_self(), BAN_CLIENT_DAEMON, &aneConn);
    IOObjectRelease(aneSvc);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "native-aned: AppleVirtIONeuralEngineDevice daemon open failed 0x%x\n", kr);
        if (cdspConn) IOServiceClose(cdspConn);
        return 3;
    }

    mach_vm_address_t mapAddr = 0;
    mach_vm_size_t mapSize = 0;
    kr = IOConnectMapMemory64(aneConn, BAN_MEMORY_QUEUE, mach_task_self(), &mapAddr, &mapSize, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || !mapAddr) {
        fprintf(stderr, "native-aned: map shared queue failed 0x%x\n", kr);
        IOServiceClose(aneConn);
        if (cdspConn) IOServiceClose(cdspConn);
        return 4;
    }
    auto *slots = reinterpret_cast<BanSharedSlot *>(mapAddr);

    BanDaemonConfig cfg = {};
    cfg.interfaceVersion  = 3U;
    cfg.boardType         = 0x110ULL;
    cfg.outputSurfaceSize = 0x10000ULL;
    cfg.capabilityMask    = 0x4ULL;
    strlcpy(cfg.architecture, "h16g", sizeof(cfg.architecture));
    strlcpy(cfg.variant,      "h16c", sizeof(cfg.variant));
    kr = IOConnectCallStructMethod(aneConn, BAN_DAEMON_READY, &cfg, sizeof(cfg), NULL, NULL);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "native-aned: BAN_DAEMON_READY failed 0x%x\n", kr);
        IOServiceClose(aneConn);
        if (cdspConn) IOServiceClose(cdspConn);
        return 5;
    }
    fprintf(stderr, "native-aned: ready (cdsp=%d, skel=%s, compiler=%s)\n",
            cdspReady ? 1 : 0, skelPath.c_str(), compilerPath.c_str());

    std::unordered_map<std::string, uint64_t> uuidToToken;
    uint64_t reqSeq = 0;

    while (!gStop) {
        uint64_t req[4] = {};
        uint32_t cnt = 4;
        kr = IOConnectCallScalarMethod(aneConn, BAN_WAIT_REQ, NULL, 0, req, &cnt);
        if (kr == kIOReturnTimeout) continue;
        if (kr != KERN_SUCCESS) { usleep(10000); continue; }

        const uint64_t reqId   = req[0];
        const uint64_t slotIdx = req[1];
        const uint64_t inLen   = req[2];
        if (slotIdx >= BAN_SLOT_COUNT) continue;

        std::atomic_thread_fence(std::memory_order_acquire);
        BanSharedSlot &slot = slots[slotIdx];
        const uint32_t sel = slot.meta.selector;
        slot.meta.outScalarCount = 0;
        size_t outLen = 0;
        kern_return_t status = kIOReturnUnsupported;
        ++reqSeq;

        @autoreleasepool {
            if (sel == BAN_VALIDATE && inLen >= sizeof(ValidateReq0x11)) {
                ValidateReq0x11 vreq = {};
                memcpy(&vreq, slot.input, sizeof(vreq));
                std::vector<uint8_t> mil, weights;
                if (vreq.milTextIOSurfaceID && vreq.milTextLength > 0) {
                    surfRead(aneConn, reqId, slotIdx, vreq.milTextIOSurfaceID, vreq.milTextLength, mil);
                }
                const uint32_t nf = vreq.numFiles < 32U ? vreq.numFiles : 32U;
                for (uint32_t i = 0; i < nf; ++i) {
                    std::string fn(vreq.fileNames[i], strnlen(vreq.fileNames[i], 0x28));
                    if (mil.empty() && fn.find("mil") != std::string::npos) {
                        surfRead(aneConn, reqId, slotIdx, vreq.fileIOSID[i], vreq.fileSizes[i], mil);
                    } else if (weights.empty() && (fn.find("weight") != std::string::npos || fn.find(".bin") != std::string::npos)) {
                        surfRead(aneConn, reqId, slotIdx, vreq.fileIOSID[i], vreq.fileSizes[i], weights);
                    }
                }
                if (!mil.empty() && vreq.outputIOSurfaceID) {
                    char base[64];
                    snprintf(base, sizeof(base), "/tmp/na_val_%llu", (unsigned long long)reqSeq);
                    std::string milP = std::string(base) + ".mil";
                    std::string wP   = weights.empty() ? "" : (std::string(base) + ".bin");
                    std::string pP   = std::string(base) + ".plan";
                    std::string vP   = std::string(base) + ".bplist";
                    writeFileBytes(milP, mil.data(), mil.size());
                    if (!wP.empty()) writeFileBytes(wP, weights.data(), weights.size());
                    (void)runCompiler(compilerPath, milP, wP, pP, vP, vreq.version);
                    std::vector<uint8_t> bplist;
                    if (readFileBytes(vP, bplist) &&
                        surfWrite(aneConn, reqId, slotIdx, vreq.outputIOSurfaceID, bplist.data(), bplist.size())) {
                        slot.meta.outScalars[0] = bplist.size();
                        slot.meta.outScalarCount = 1;
                        status = KERN_SUCCESS;
                    }
                    unlink(milP.c_str()); if (!wP.empty()) unlink(wP.c_str());
                    unlink(pP.c_str()); unlink(vP.c_str());
                }
            } else if (sel == BAN_DICTIONARY && inLen > 0 && inLen <= BAN_INPUT_MAX) {
                CFStringRef errStr = NULL;
                CFTypeRef obj = IOCFUnserializeWithSize((const char *)slot.input, (size_t)inLen,
                                                        kCFAllocatorDefault, 0, &errStr);
                if (errStr) CFRelease(errStr);
                NSDictionary *reqDict = (obj && CFGetTypeID(obj) == CFDictionaryGetTypeID())
                    ? (__bridge_transfer NSDictionary *)obj : nil;
                if (obj && !reqDict) CFRelease(obj);

                if (reqDict) {
                    NSInteger cmd = [reqDict[@"command"] integerValue];
                    NSString *uuidStr = reqDict[@"uuid"] ?: reqDict[@"modelCacheURLIdentifier"] ?: @"";
                    std::string uuid = uuidStr.UTF8String ?: "";
                    uint64_t ph = [reqDict[@"programHandle"] unsignedLongLongValue];

                    if (cmd == 3) { // unload
                        if (ph) IOConnectCallScalarMethod(aneConn, NA_RELEASE, &ph, 1, NULL, NULL);
                        outLen = serializeReply(@{
                            @"success": @1, @"errorCode": @0, @"errorLength": @0,
                            @"state": @0, @"programHandle": @(ph),
                        }, slot.output, BAN_OUTPUT_MAX);
                        status = KERN_SUCCESS;
                    } else if (cmd == 6 || cmd == 7 || reqDict[@"ioSIDHashString"] != nil) {
                        outLen = serializeReply(@{
                            @"success": @0, @"errorCode": @0, @"errorLength": @0,
                        }, slot.output, BAN_OUTPUT_MAX);
                        status = KERN_SUCCESS;
                    } else if (cmd == 13 || cmd == 14) {
                        outLen = serializeReply(@{
                            @"success": @1, @"errorCode": @0, @"errorLength": @0,
                            @"state": @3, @"programHandle": @(ph),
                        }, slot.output, BAN_OUTPUT_MAX);
                        status = KERN_SUCCESS;
                    } else if (cmd == 1 || cmd == 2) {
                        uint64_t token = 0;
                        if (cmd == 2 && !uuid.empty() && uuidToToken.count(uuid)) {
                            token = uuidToToken[uuid];
                        } else {
                            std::vector<uint8_t> mil, weights;
                            NSInteger nf = [reqDict[@"numModelFiles"] integerValue];
                            for (NSInteger i = 0; i < nf && i < 32; ++i) {
                                NSString *fn = reqDict[[NSString stringWithFormat:@"fileName%ld", (long)i]];
                                uint32_t sid = [reqDict[[NSString stringWithFormat:@"fileIOSID%ld", (long)i]] unsignedIntValue];
                                uint64_t fl  = [reqDict[[NSString stringWithFormat:@"fileLength%ld", (long)i]] unsignedLongLongValue];
                                if (!fn || !sid) continue;
                                std::string sfn = fn.UTF8String ?: "";
                                if (mil.empty() && sfn.find("mil") != std::string::npos) {
                                    surfRead(aneConn, reqId, slotIdx, sid, fl, mil);
                                } else if (weights.empty() && (sfn.find("weight") != std::string::npos || sfn.find(".bin") != std::string::npos)) {
                                    surfRead(aneConn, reqId, slotIdx, sid, fl, weights);
                                }
                            }
                            if (!mil.empty() && cdspReady) {
                                char base[64];
                                snprintf(base, sizeof(base), "/tmp/na_cmp_%llu", (unsigned long long)reqSeq);
                                std::string milP = std::string(base) + ".mil";
                                std::string wP   = weights.empty() ? "" : (std::string(base) + ".bin");
                                std::string pP   = std::string(base) + ".plan";
                                writeFileBytes(milP, mil.data(), mil.size());
                                if (!wP.empty()) writeFileBytes(wP, weights.data(), weights.size());
                                if (runCompiler(compilerPath, milP, wP, pP, "", 0) == 0) {
                                    std::vector<uint8_t> planBuf;
                                    if (readFileBytes(pP, planBuf) && planBuf.size() >= sizeof(NaPlan)) {
                                        size_t tokSz = sizeof(token);
                                        if (IOConnectCallStructMethod(aneConn, NA_LOAD, planBuf.data(), planBuf.size(),
                                                                      &token, &tokSz) == KERN_SUCCESS && token != 0) {
                                            if (!uuid.empty()) uuidToToken[uuid] = token;
                                        }
                                    }
                                }
                                unlink(milP.c_str()); if (!wP.empty()) unlink(wP.c_str());
                                unlink(pP.c_str());
                            }
                        }
                        if (token != 0) {
                            uint32_t attrSid = [reqDict[@"ioSIDModelAttributes"] unsignedIntValue];
                            size_t attrLen = 0;
                            if (attrSid) {
                                const char *attrJson = "{\"ANEFModelDescription\":{\"ANEFModelInput16KAlignmentArray\":[1],\"ANEFModelOutput16KAlignmentArray\":[1],\"ANEFModelProcedures\":{},\"kANEFModelInputSymbolsArrayKey\":[\"x\"],\"kANEFModelOutputSymbolsArrayKey\":[\"y\"],\"kANEFModelProcedureNameToIDMapKey\":{\"main\":0}},\"NetworkStatusList\":[{\"Name\":\"main\",\"LiveInputList\":[],\"LiveOutputList\":[]}]}";
                                attrLen = strlen(attrJson);
                                surfWrite(aneConn, reqId, slotIdx, attrSid, (const uint8_t *)attrJson, attrLen);
                            }
                            outLen = serializeReply(@{
                                @"success": @1, @"errorCode": @0, @"errorLength": @0,
                                @"modelAttributeLength": @(attrLen),
                                @"state": @(cmd == 1 ? 2 : 3),
                                @"programHandle": @(token),
                                @"intermediateBufferHandle": @(token | 0x80000000ULL),
                                @"queueDepth": @16, @"hwExecutionTime": @100,
                                @"performanceStatsLength": @0, @"string_id": @(token),
                                @"modelCacheURLIdentifier": uuidStr.length ? uuidStr : [NSString stringWithFormat:@"%llu", (unsigned long long)token],
                            }, slot.output, BAN_OUTPUT_MAX);
                            status = KERN_SUCCESS;
                        } else {
                            outLen = serializeReply(@{
                                @"success": @0, @"errorCode": @1, @"errorLength": @0,
                            }, slot.output, BAN_OUTPUT_MAX);
                            status = KERN_SUCCESS;
                        }
                    }
                }
            }
        }

        std::atomic_thread_fence(std::memory_order_release);
        uint64_t done[4] = { reqId, slotIdx, outLen, (uint32_t)status };
        (void)IOConnectCallScalarMethod(aneConn, BAN_COMPLETE_REQ, done, 4, NULL, NULL);
    }

    if (cdspConn) {
        uint64_t unbind = 0;
        (void)IOConnectCallScalarMethod(cdspConn, QCOM_CDSP_SEL_BIND_NATIVE_ANE, &unbind, 1, NULL, NULL);
        IOServiceClose(cdspConn);
    }
    IOServiceClose(aneConn);
    return 0;
}
