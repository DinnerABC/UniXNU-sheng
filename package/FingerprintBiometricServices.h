// SPDX-License-Identifier: BSD-2-Clause-Patent
// Kernel AppleBiometricServices IOService + IOUserClient middleware bridging
// stock macOS 27.3 (26C5035r) /usr/libexec/biometrickitd (BiometricKitXPCServerMesa)
// to sheng's QTEE FPC1020 driver (FingerprintProbe.cpp / FingerprintOperations.h)
// and AppleCredentialManager (FingerprintAcmBridge.h).
// Included by FingerprintProbe.cpp after FingerprintOperations.h.
#pragma once

#include "FingerprintBiometricProtocol.h"
#include "FingerprintAcmBridge.h"

extern "C" int native_aks_bio_unlocked(void) __attribute__((weak_import));

class AppleBiometricServices;
class AppleBiometricServicesUserClient;

class AppleBiometricServices : public IOService {
    OSDeclareDefaultStructors(AppleBiometricServices)

public:
    virtual bool start(IOService *provider) override;
    virtual void stop(IOService *provider) override;

    IOReturn handleCommand(const void *inBuf, size_t inSize, void *outBuf, size_t *ioOutSize);
    void onCatalogUpdated(uint32_t ownerUid, const uint32_t *ids, uint32_t count);
    void notifyClients(const FpMesa::NotifyHeader &hdr);
    void runMatchWorker();

private:
    bool tryBootstrapCatalog();
    bool exportQteeDbToStaged(uint32_t ownerUid);
    bool importCatacombBlob(const uint8_t *data, size_t len);
    void clearStagedSaveBlob();
    void runNativeEnroll(const FpMesa::PendingEnroll &req);
    IOLock *protoLock = nullptr;
    FpMesa::ProtocolState proto;
    FpAcmBridge::Bridge acm;
    uint8_t *stagedSaveBlob = nullptr;
    size_t stagedSaveSize = 0u;
    uint8_t nativeSecret[32]{};
    bool hasNativeSecret = false;
    UnixnuFpOwnerRecord nativeOwnerRecord{};
    volatile uint32_t matchRequested = 0;
    volatile uint32_t enrollRequested = 0;
    volatile uint32_t cancelRequested = 0;
    volatile uint32_t stopping = 0;
    volatile uint32_t catalogReady = 0;
    volatile uint32_t bootstrapBusy = 0;
};

class AppleBiometricServicesUserClient : public IOUserClient {
    OSDeclareDefaultStructors(AppleBiometricServicesUserClient)

public:
    virtual bool initWithTask(task_t owningTask, void *securityToken, UInt32 type,
                              OSDictionary *properties) override;
    virtual bool start(IOService *provider) override;
    virtual void stop(IOService *provider) override;
    virtual IOReturn clientClose() override;
    virtual IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                                    IOExternalMethodDispatch *dispatch, OSObject *target,
                                    void *reference) override;

private:
    AppleBiometricServices *owner = nullptr;
};

OSDefineMetaClassAndStructors(AppleBiometricServices, IOService)
OSDefineMetaClassAndStructors(AppleBiometricServicesUserClient, IOUserClient)

namespace {
static AppleBiometricServices *gBioService = nullptr;

static uint64_t bioTimestampUs() {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000u;
}

static void bioMatchWorkerEntry(void *arg, wait_result_t) {
    thread_set_thread_name(current_thread(), "apple-biometric-services");
    auto *svc = static_cast<AppleBiometricServices *>(arg);
    if (svc) svc->runMatchWorker();
}
} // namespace

bool AppleBiometricServices::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    protoLock = IOLockAlloc();
    if (!protoLock) return false;
    proto.init();
    acm = {};
    matchRequested = 0;
    enrollRequested = 0;
    cancelRequested = 0;
    stopping = 0;
    catalogReady = 0;
    bootstrapBusy = 0;
    stagedSaveBlob = nullptr;
    stagedSaveSize = 0u;
    hasNativeSecret = false;
    memset(nativeSecret, 0, sizeof(nativeSecret));
    memset(&nativeOwnerRecord, 0, sizeof(nativeOwnerRecord));

    setProperty("IOUserClientClass", "AppleBiometricServicesUserClient");
    setProperty("IOMatchCategory", "com_apple_driver_AppleBiometricServices");

    thread_t worker = nullptr;
    if (kernel_thread_start(bioMatchWorkerEntry, this, &worker) == KERN_SUCCESS) {
        thread_deallocate(worker);
    }
    registerService();
    IOLog("[fingerprint] AppleBiometricServices registered\n");
    return true;
}

void AppleBiometricServices::stop(IOService *provider) {
    __atomic_store_n(&stopping, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&cancelRequested, 1u, __ATOMIC_RELEASE);
    if (gBioService == this) gBioService = nullptr;
    clearStagedSaveBlob();
    zeroSensitive(nativeSecret, sizeof(nativeSecret));
    zeroSensitive(&nativeOwnerRecord, sizeof(nativeOwnerRecord));
    if (protoLock) {
        IOLockFree(protoLock);
        protoLock = nullptr;
    }
    IOService::stop(provider);
}

void AppleBiometricServices::clearStagedSaveBlob() {
    if (stagedSaveBlob) {
        zeroSensitive(stagedSaveBlob, stagedSaveSize);
        IOFreeData(stagedSaveBlob, stagedSaveSize);
        stagedSaveBlob = nullptr;
        stagedSaveSize = 0u;
    }
}

bool AppleBiometricServices::exportQteeDbToStaged(uint32_t ownerUid) {
    if (!gFp.cmdLock) return false;
    clearStagedSaveBlob();

    uint32_t qteeBlobSize = 0u;
    uint8_t *buf = nullptr;
    size_t totalSize = 0u;
    bool ok = false;

    IOLockLock(gFp.cmdLock);
    if (!fpSessionActive() && !legacyClients && !recovery.blocked() &&
        gFp.appController && gFp.state.bio_state == ShengFpBioReady) {
        if (fpCommand(SHENG_FP_TA_TARGET_DB, SHENG_FP_TA_DB_GET_WRAPPED_SIZE) == 0) {
            qteeBlobSize = sheng_fp_get_le32(fpBuffer() + 20);
            if (qteeBlobSize > 0u && qteeBlobSize <= UNIXNU_FP_MAX_BLOB) {
                totalSize = sizeof(FpMesa::NativeCatacombBlobHeader) + qteeBlobSize;
                buf = static_cast<uint8_t *>(IOMallocData(totalSize));
                if (buf) {
                    memset(buf, 0, totalSize);
                    FpMesa::NativeCatacombBlobHeader hdr{};
                    hdr.magic = FpMesa::kNativeCatacombMagic;
                    hdr.version = FpMesa::kNativeCatacombVersion;
                    hdr.ownerUid = ownerUid;
                    hdr.qteeBlobSize = qteeBlobSize;
                    hdr.ownerRecordLen = nativeOwnerRecord.length <= sizeof(hdr.ownerRecord)
                                             ? nativeOwnerRecord.length
                                             : 0u;
                    if (hasNativeSecret) memcpy(hdr.secret, nativeSecret, sizeof(hdr.secret));
                    if (hdr.ownerRecordLen > 0u) {
                        memcpy(hdr.ownerRecord, nativeOwnerRecord.bytes, hdr.ownerRecordLen);
                    }
                    memcpy(buf, &hdr, sizeof(hdr));

                    if (fpCommand(SHENG_FP_TA_TARGET_DB, 15) == 0) {
                        uint8_t *b = fpBuffer();
                        sheng_fp_pack_ta_cmd(b, gFp.qseeCmd.size, SHENG_FP_TA_TARGET_DB, 14, 128);
                        sheng_fp_put_le32(b + 24, 0u); // export
                        sheng_fp_put_le32(b + 28, qteeBlobSize);
                        int32_t status = -1;
                        if (sendTaCmdLocked(128, status) == 0 && status == 0) {
                            size_t cursor = 0u;
                            ok = true;
                            while (cursor < qteeBlobSize && ok) {
                                const size_t left = qteeBlobSize - cursor;
                                const size_t n = left < sizeof(UnixnuFpChunk::bytes)
                                                     ? left
                                                     : sizeof(UnixnuFpChunk::bytes);
                                const uint32_t cmdSize = (n + 32u < 128u) ? 128u : static_cast<uint32_t>(n + 32u);
                                if (!sheng_fp_pack_ta_cmd(b, gFp.qseeCmd.size, SHENG_FP_TA_TARGET_DB, 16, cmdSize)) {
                                    ok = false;
                                    break;
                                }
                                sheng_fp_put_le32(b + 20, static_cast<uint32_t>(n));
                                int32_t rem = -1;
                                if (sendTaCmdLocked(cmdSize, rem) != 0 || rem != static_cast<int32_t>(left - n)) {
                                    ok = false;
                                    break;
                                }
                                memcpy(buf + sizeof(hdr) + cursor, b + 24, n);
                                cursor += n;
                            }
                            (void)fpCommand(SHENG_FP_TA_TARGET_DB, 15);
                        }
                    }
                }
            }
        }
    }
    IOLockUnlock(gFp.cmdLock);

    if (ok && buf) {
        stagedSaveBlob = buf;
        stagedSaveSize = totalSize;
        return true;
    }
    if (buf) {
        zeroSensitive(buf, totalSize);
        IOFreeData(buf, totalSize);
    }
    return false;
}

bool AppleBiometricServices::importCatacombBlob(const uint8_t *data, size_t len) {
    if (!data || len < sizeof(FpMesa::NativeCatacombBlobHeader)) return false;
    FpMesa::NativeCatacombBlobHeader hdr{};
    memcpy(&hdr, data, sizeof(hdr));
    if (hdr.magic != FpMesa::kNativeCatacombMagic ||
        hdr.version != FpMesa::kNativeCatacombVersion ||
        hdr.qteeBlobSize == 0u ||
        hdr.qteeBlobSize > UNIXNU_FP_MAX_BLOB ||
        len < sizeof(hdr) + hdr.qteeBlobSize) {
        return false;
    }
    if (!gFp.cmdLock) return false;

    const uint8_t *blob = data + sizeof(hdr);
    const size_t blobSize = hdr.qteeBlobSize;
    uint32_t ids[UNIXNU_FP_MAX_IDS]{};
    uint32_t count = 0u;
    bool loaded = false;

    IOLockLock(gFp.cmdLock);
    if (!fpSessionActive() && !legacyClients && !recovery.blocked() &&
        gFp.appController && gFp.state.bio_state == ShengFpBioReady) {
        if (fpCommand(SHENG_FP_TA_TARGET_DB, 15) == 0) {
            uint8_t *b = fpBuffer();
            sheng_fp_pack_ta_cmd(b, gFp.qseeCmd.size, SHENG_FP_TA_TARGET_DB, 14, 128);
            sheng_fp_put_le32(b + 24, 1u); // load
            sheng_fp_put_le32(b + 28, static_cast<uint32_t>(blobSize));
            int32_t status = -1;
            if (sendTaCmdLocked(128, status) == 0 && status == 0) {
                size_t cursor = 0u;
                bool ok = true;
                while (cursor < blobSize && ok) {
                    const size_t left = blobSize - cursor;
                    const size_t n = left < sizeof(UnixnuFpChunk::bytes)
                                         ? left
                                         : sizeof(UnixnuFpChunk::bytes);
                    const uint32_t cmdSize = (n + 32u < 128u) ? 128u : static_cast<uint32_t>(n + 32u);
                    if (!sheng_fp_pack_ta_cmd(b, gFp.qseeCmd.size, SHENG_FP_TA_TARGET_DB, 17, cmdSize)) {
                        ok = false;
                        break;
                    }
                    sheng_fp_put_le32(b + 20, static_cast<uint32_t>(n));
                    memcpy(b + 24, blob + cursor, n);
                    int32_t rem = -1;
                    if (sendTaCmdLocked(cmdSize, rem) != 0 || rem != static_cast<int32_t>(left - n)) {
                        ok = false;
                        break;
                    }
                    cursor += n;
                }
                (void)fpCommand(SHENG_FP_TA_TARGET_DB, 15);
                if (ok && fpBio(20, 1) == 0 && readIds(ids, count) == 0) {
                    loaded = true;
                }
            }
        }
    }
    IOLockUnlock(gFp.cmdLock);

    if (loaded) {
        if (hdr.ownerRecordLen > 0u && hdr.ownerRecordLen <= sizeof(nativeOwnerRecord.bytes)) {
            memcpy(nativeSecret, hdr.secret, sizeof(nativeSecret));
            hasNativeSecret = true;
            nativeOwnerRecord.length = hdr.ownerRecordLen;
            memcpy(nativeOwnerRecord.bytes, hdr.ownerRecord, hdr.ownerRecordLen);
        }
        onCatalogUpdated(hdr.ownerUid ? hdr.ownerUid : 501u, ids, count);
        IOLog("[fingerprint] AppleBiometricServices loaded native catacomb: uid=%u count=%u\n",
              hdr.ownerUid ? hdr.ownerUid : 501u, count);
    }
    return loaded;
}

void AppleBiometricServices::notifyClients(const FpMesa::NotifyHeader &hdr) {
    FpMesa::NotifyHeader copy = hdr;
    messageClients(FpMesa::kIoKitMessageBiometric, &copy, sizeof(copy));
}

void AppleBiometricServices::onCatalogUpdated(uint32_t ownerUid, const uint32_t *ids, uint32_t count) {
    if (!protoLock) return;
    IOLockLock(protoLock);
    proto.updateCatalog(ownerUid, ids, count);
    const bool hasIds = proto.catalogLoaded && proto.count > 0u;
    FpMesa::NotifyHeader hdr = proto.buildStatusNotification(FpMesa::kStatusTemplateListUpdated, bioTimestampUs());
    IOLockUnlock(protoLock);

    __atomic_store_n(&catalogReady, hasIds ? 1u : 0u, __ATOMIC_RELEASE);
    (void)acm.setBiometryAvailable(hasIds);
    notifyClients(hdr);
    IOLog("[fingerprint] AppleBiometricServices catalog updated: uid=%u count=%u\n", ownerUid, count);
}

IOReturn AppleBiometricServices::handleCommand(const void *inBuf, size_t inSize,
                                               void *outBuf, size_t *ioOutSize) {
    if (!protoLock) return kIOReturnNotReady;
    uint16_t hdrCmd = 0u;
    if (inBuf && inSize >= sizeof(FpMesa::CmdHeader)) {
        FpMesa::CmdHeader hdr{};
        memcpy(&hdr, inBuf, sizeof(hdr));
        hdrCmd = hdr.cmd;
        if (hdr.magic == FpMesa::kCmdMagic) {
            const uint8_t *payload = static_cast<const uint8_t *>(inBuf) + sizeof(FpMesa::CmdHeader);
            const size_t payloadLen = inSize - sizeof(FpMesa::CmdHeader);

            // Handle native Catacomb persistence outside protoLock (uses gFp.cmdLock).
            if (hdr.cmd == FpMesa::kCmdPrepareSaveCatacomb) {
                uint32_t uid = 501u;
                if (payloadLen >= 4u) {
                    uint32_t rawUid = 0u;
                    memcpy(&rawUid, payload, 4u);
                    if (rawUid != 0u && rawUid != 0xFFFFFFFFu) uid = rawUid;
                }
                const bool exported = exportQteeDbToStaged(uid);
                uint32_t outSizeVal = exported
                                          ? static_cast<uint32_t>(stagedSaveSize)
                                          : static_cast<uint32_t>(sizeof(FpMesa::NativeCatacombBlobHeader));
                const size_t cap = ioOutSize ? *ioOutSize : 0u;
                if (!outBuf || !ioOutSize || cap < sizeof(outSizeVal)) {
                    IOLog("[fingerprint] catacomb prepare failed: exported=%d size=%u cap=%zu\n",
                          exported ? 1 : 0, outSizeVal, cap);
                    return kIOReturnError;
                }
                memcpy(outBuf, &outSizeVal, sizeof(outSizeVal));
                *ioOutSize = sizeof(outSizeVal);
                IOLog("[fingerprint] catacomb prepare ok: uid=%u exported=%d size=%u\n",
                      uid, exported ? 1 : 0, outSizeVal);
                return kIOReturnSuccess;
            }
            if (hdr.cmd == FpMesa::kCmdCompleteSaveCatacomb) {
                const size_t cap = ioOutSize ? *ioOutSize : 0u;
                if (!outBuf || !ioOutSize) {
                    IOLog("[fingerprint] catacomb complete failed: null outBuf/ioOutSize staged=%zu\n",
                          stagedSaveSize);
                    return kIOReturnError;
                }
                if (stagedSaveBlob && stagedSaveSize > 0u) {
                    if (cap < stagedSaveSize) {
                        IOLog("[fingerprint] catacomb complete failed: cap=%zu < staged=%zu\n",
                              cap, stagedSaveSize);
                        return kIOReturnError;
                    }
                    memcpy(outBuf, stagedSaveBlob, stagedSaveSize);
                    *ioOutSize = stagedSaveSize;
                    IOLog("[fingerprint] catacomb complete ok: bytes=%zu\n", stagedSaveSize);
                    return kIOReturnSuccess;
                }
                FpMesa::NativeCatacombBlobHeader emptyHdr{};
                emptyHdr.magic = FpMesa::kNativeCatacombMagic;
                emptyHdr.version = FpMesa::kNativeCatacombVersion;
                if (cap < sizeof(emptyHdr)) {
                    IOLog("[fingerprint] catacomb complete failed: cap=%zu < emptyHdr=%zu\n",
                          cap, sizeof(emptyHdr));
                    return kIOReturnError;
                }
                memcpy(outBuf, &emptyHdr, sizeof(emptyHdr));
                *ioOutSize = sizeof(emptyHdr);
                IOLog("[fingerprint] catacomb complete ok: empty bytes=%zu\n", sizeof(emptyHdr));
                return kIOReturnSuccess;
            }
            if (hdr.cmd == FpMesa::kCmdConfirmSaveCatacomb) {
                clearStagedSaveBlob();
                if (ioOutSize) *ioOutSize = 0u;
                IOLog("[fingerprint] catacomb confirm ok\n");
                return kIOReturnSuccess;
            }
            if (hdr.cmd == FpMesa::kCmdLoadCatacomb) {
                bool ok = false;
                if (payloadLen >= sizeof(FpMesa::NativeCatacombBlobHeader)) {
                    ok = importCatacombBlob(payload, payloadLen);
                }
                IOLog("[fingerprint] catacomb load: payload=%zu loaded=%d\n", payloadLen, ok ? 1 : 0);
                if (ioOutSize) *ioOutSize = 0u;
                return kIOReturnSuccess;
            }
            if (hdr.cmd == FpMesa::kCmdRemoveIdentity) {
                if (payloadLen >= sizeof(FpMesa::IdentityEntry)) {
                    FpMesa::IdentityEntry entry{};
                    memcpy(&entry, payload, sizeof(entry));
                    uint32_t fid = 0u;
                    bool found = false;
                    IOLockLock(protoLock);
                    found = proto.findTemplateIdByUuid(entry.uuid, &fid);
                    IOLockUnlock(protoLock);
                    if (found && fid != 0u && gFp.cmdLock) {
                        uint32_t ids[UNIXNU_FP_MAX_IDS]{};
                        uint32_t count = 0u;
                        bool deleted = false;
                        IOLockLock(gFp.cmdLock);
                        if (!fpSessionActive() && !legacyClients && !recovery.blocked() &&
                            gFp.appController && gFp.state.bio_state == ShengFpBioReady) {
                            if (fpBio(SHENG_FP_TA_BIO_DELETE_FP, fid) == 0 && readIds(ids, count) == 0) {
                                deleted = true;
                            }
                        }
                        IOLockUnlock(gFp.cmdLock);
                        if (deleted) {
                            onCatalogUpdated(entry.userId ? entry.userId : 501u, ids, count);
                        }
                        IOLog("[fingerprint] native removeIdentity uid=%u fid=%u deleted=%d remCount=%u\n",
                              entry.userId, fid, deleted ? 1 : 0, count);
                    }
                }
                if (ioOutSize) *ioOutSize = 0u;
                return kIOReturnSuccess;
            }
        }
    }

    const size_t inOutCap = ioOutSize ? *ioOutSize : 0u;
    bool startMatch = false;
    bool cancelMatch = false;
    bool startEnroll = false;
    bool notifyCanceled = false;
    IOLockLock(protoLock);
    int rc = proto.handleCommand(inBuf, inSize, outBuf, ioOutSize,
                                 &startMatch, &cancelMatch, &startEnroll, &notifyCanceled);
    IOLockUnlock(protoLock);

    if (cancelMatch) {
        __atomic_store_n(&cancelRequested, 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&matchRequested, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&enrollRequested, 0u, __ATOMIC_RELEASE);
        if (notifyCanceled) {
            notifyClients(proto.buildStatusNotification(FpMesa::kStatusOperationCanceled, bioTimestampUs()));
        }
    }
    if (startMatch) {
        __atomic_store_n(&cancelRequested, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&enrollRequested, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&matchRequested, 1u, __ATOMIC_RELEASE);
    }
    if (startEnroll) {
        __atomic_store_n(&cancelRequested, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&matchRequested, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&enrollRequested, 1u, __ATOMIC_RELEASE);
    }
    if (hdrCmd == FpMesa::kCmdMatch || hdrCmd == FpMesa::kCmdCancel ||
        hdrCmd == FpMesa::kCmdPresenceDetect || hdrCmd == FpMesa::kCmdEnroll) {
        IOLog("[fingerprint] AppleBiometricServices op cmd=0x%x in=%zu rc=%d startM=%d ext=%d cancel=%d notifyC=%d startE=%d\n",
              static_cast<unsigned>(hdrCmd), inSize, rc,
              startMatch ? 1 : 0, (startMatch && proto.match.extendEnroll) ? 1 : 0,
              cancelMatch ? 1 : 0, notifyCanceled ? 1 : 0, startEnroll ? 1 : 0);
    } else if (rc != 0) {
        IOLog("[fingerprint] AppleBiometricServices cmd=0x%x in=%zu outCap=%zu rc=%d\n",
              static_cast<unsigned>(hdrCmd), inSize, inOutCap, rc);
    }
    return rc == 0 ? kIOReturnSuccess : kIOReturnError;
}

bool AppleBiometricServices::tryBootstrapCatalog() {
    if (!sheng_fw_open || !sheng_fw_read || !sheng_fw_close) return false;
    if (!gFp.cmdLock) return false;
    if (__atomic_load_n(&catalogReady, __ATOMIC_ACQUIRE) != 0u) return true;
    if (__atomic_exchange_n(&bootstrapBusy, 1u, __ATOMIC_ACQ_REL) != 0u) return false;

    auto releaseBusy = [&]() {
        __atomic_store_n(&bootstrapBusy, 0u, __ATOMIC_RELEASE);
    };

    // Read owner_uid (optional; default 501).
    uint32_t ownerUid = 501u;
    void *uh = nullptr;
    uint64_t ulen = 0;
    if (sheng_fw_open("/private/var/db/sheng-fp/owner_uid", &uh, &ulen) == 0 && uh) {
        char ubuf[32]{};
        size_t toRead = ulen < sizeof(ubuf) - 1 ? static_cast<size_t>(ulen) : sizeof(ubuf) - 1;
        if (toRead > 0 && sheng_fw_read(uh, 0, ubuf, toRead) == 0) {
            uint32_t parsed = 0;
            bool any = false;
            for (size_t i = 0; i < toRead && ubuf[i] >= '0' && ubuf[i] <= '9'; ++i) {
                parsed = parsed * 10u + static_cast<uint32_t>(ubuf[i] - '0');
                any = true;
            }
            if (any && parsed > 0u) ownerUid = parsed;
        }
        sheng_fw_close(uh);
    }

    // Read-only load of existing encrypted db.bin into FPC TA to enumerate enrolled templates.
    void *dh = nullptr;
    uint64_t dlen = 0;
    if (sheng_fw_open("/private/var/db/sheng-fp/db.bin", &dh, &dlen) != 0 || !dh) {
        releaseBusy();
        return false;
    }
    if (dlen == 0u || dlen > UNIXNU_FP_MAX_BLOB) {
        sheng_fw_close(dh);
        releaseBusy();
        return false;
    }
    const size_t blobSize = static_cast<size_t>(dlen);
    uint8_t *blob = static_cast<uint8_t *>(IOMallocData(blobSize));
    if (!blob) {
        sheng_fw_close(dh);
        releaseBusy();
        return false;
    }
    const int rrc = sheng_fw_read(dh, 0, blob, blobSize);
    sheng_fw_close(dh);
    if (rrc != 0) {
        zeroSensitive(blob, blobSize);
        IOFreeData(blob, blobSize);
        releaseBusy();
        return false;
    }

    uint32_t ids[UNIXNU_FP_MAX_IDS]{};
    uint32_t count = 0u;
    bool loaded = false;
    IOLockLock(gFp.cmdLock);
    if (!fpSessionActive() && !legacyClients && !recovery.blocked() &&
        gFp.appController && gFp.state.bio_state == ShengFpBioReady) {
        // Transfer blob into FPC TA in chunks and enumerate real hardware template IDs.
        if (fpCommand(SHENG_FP_TA_TARGET_DB, 15) == 0) {
            uint8_t *b = fpBuffer();
            sheng_fp_pack_ta_cmd(b, gFp.qseeCmd.size, SHENG_FP_TA_TARGET_DB, 14, 128);
            sheng_fp_put_le32(b + 24, 1u);
            sheng_fp_put_le32(b + 28, static_cast<uint32_t>(blobSize));
            int32_t status = -1;
            if (sendTaCmdLocked(128, status) == 0 && status == 0) {
                size_t cursor = 0;
                bool ok = true;
                while (cursor < blobSize && ok) {
                    const size_t left = blobSize - cursor;
                    const size_t n = left < sizeof(UnixnuFpChunk::bytes) ? left : sizeof(UnixnuFpChunk::bytes);
                    const uint32_t cmdSize = (n + 32u < 128u) ? 128u : static_cast<uint32_t>(n + 32u);
                    if (!sheng_fp_pack_ta_cmd(b, gFp.qseeCmd.size, SHENG_FP_TA_TARGET_DB, 17, cmdSize)) {
                        ok = false;
                        break;
                    }
                    sheng_fp_put_le32(b + 20, static_cast<uint32_t>(n));
                    memcpy(b + 24, blob + cursor, n);
                    int32_t rem = -1;
                    if (sendTaCmdLocked(cmdSize, rem) != 0 || rem != static_cast<int32_t>(left - n)) {
                        ok = false;
                        break;
                    }
                    cursor += n;
                }
                (void)fpCommand(SHENG_FP_TA_TARGET_DB, 15);
                if (ok && fpBio(20, 1) == 0 && readIds(ids, count) == 0) {
                    loaded = true;
                }
            }
        }
    }
    IOLockUnlock(gFp.cmdLock);

    zeroSensitive(blob, blobSize);
    IOFreeData(blob, blobSize);

    if (loaded) {
        onCatalogUpdated(ownerUid, ids, count);
        IOLog("[fingerprint] AppleBiometricServices boot catalog loaded: uid=%u count=%u\n",
              ownerUid, count);
    }
    releaseBusy();
    return loaded;
}

void AppleBiometricServices::runMatchWorker() {
    // Plan A: do not auto-load legacy /var/db/sheng-fp/db.bin (KeyMint slot 10001)
    // into FPC TA RAM; native Touch ID state is loaded via kCmdLoadCatacomb (0x40)
    // and enrolled on dedicated KeyMint slot 10002.
    while (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) == 0u) {
        if (__atomic_load_n(&enrollRequested, __ATOMIC_ACQUIRE) != 0u) {
            __atomic_store_n(&enrollRequested, 0u, __ATOMIC_RELEASE);
            FpMesa::PendingEnroll ereq{};
            IOLockLock(protoLock);
            ereq = proto.enroll;
            IOLockUnlock(protoLock);
            if (ereq.active) runNativeEnroll(ereq);
            continue;
        }
        if (__atomic_load_n(&matchRequested, __ATOMIC_ACQUIRE) == 0u) {
            IOSleep(20);
            continue;
        }
        __atomic_store_n(&matchRequested, 0u, __ATOMIC_RELEASE);

        // Snapshot active match request parameters.
        FpMesa::PendingMatch req{};
        uint8_t catacombUuid[16]{};
        uint8_t catacombHash[32]{};
        uint32_t singleFid = 0u;
        IOLockLock(protoLock);
        req = proto.match;
        memcpy(catacombUuid, proto.catacombUuid, 16);
        memcpy(catacombHash, proto.catacombHash, 32);
        if (proto.count == 1u) singleFid = proto.templateIds[0];
        IOLockUnlock(protoLock);
        if (!req.active) continue;

        bool aborted = false;
        bool matchDone = false;
        bool needDeepSleep = false;
        const uint64_t deadline = nowMs() + (req.extendEnroll ? 120000u : 30000u);

        do {
            bool matched = false;
            uint32_t matchedFid = 0u;
            int32_t capStatus = -1;
            int32_t idStatus = -1;
            uint32_t mflag = 0u;
            uint32_t rawFid = 0u;
            int updRc = -1;
            uint32_t updChanged = 0u;

            // Arm sensor under cmdLock when no exclusive fp-manager session is active.
            bool armed = false;
            uint32_t startEdges = 0u;
            while (!armed && !aborted && nowMs() < deadline) {
                if (__atomic_load_n(&cancelRequested, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&stopping, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&gFp.sleeping, __ATOMIC_ACQUIRE) != 0u) {
                    aborted = true;
                    break;
                }
                if (gFp.cmdLock) {
                    IOLockLock(gFp.cmdLock);
                    if (!fpSessionActive() && !legacyClients && !recovery.blocked() &&
                        gFp.appController && gFp.state.bio_state == ShengFpBioReady) {
                        if (needDeepSleep) {
                            (void)fpCommand(SHENG_FP_TA_TARGET_SENSOR, SHENG_FP_TA_SENSOR_DEEP_SLEEP);
                            needDeepSleep = false;
                        }
                        if (fpBio(SHENG_FP_TA_BIO_BEGIN_IDENTIFY) == 0 &&
                            fpCommand(SHENG_FP_TA_TARGET_SENSOR, SHENG_FP_TA_SENSOR_WAKEUP_SETUP) == 0) {
                            uint32_t level = 0;
                            if (hwIrqRead(&gFp, &level) == 0 && sheng_fp_observe_irq(&gFp.state, level, nowMs()))
                                syncStats();
                            startEdges = gFp.state.irq_edges;
                            armed = true;
                        }
                    }
                    IOLockUnlock(gFp.cmdLock);
                }
                if (!armed) IOSleep(25);
            }

            // Wait for real finger touch on FPC1020 (re-arm every 3s if idle to recover baseline drift).
            bool touched = false;
            const uint64_t rearmAt = nowMs() + 3000u;
            while (armed && !touched && !aborted && nowMs() < deadline && nowMs() < rearmAt) {
                if (__atomic_load_n(&cancelRequested, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&stopping, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&gFp.sleeping, __ATOMIC_ACQUIRE) != 0u) {
                    aborted = true;
                    break;
                }
                if (gFp.cmdLock) {
                    IOLockLock(gFp.cmdLock);
                    uint32_t level = 0;
                    if (hwIrqRead(&gFp, &level) == 0) {
                        if (sheng_fp_observe_irq(&gFp.state, level, nowMs())) syncStats();
                        if (level || gFp.state.irq_edges != startEdges) touched = true;
                    }
                    IOLockUnlock(gFp.cmdLock);
                }
                if (!touched) IOSleep(15);
            }

            if (aborted) break;
            if (!touched) {
                if (nowMs() < deadline) {
                    needDeepSleep = true;
                    continue;
                }
                break;
            }

            notifyClients(proto.buildStatusNotification(FpMesa::kStatusFingerOn, bioTimestampUs()));
            IOSleep(60); // sensor settle window matching FingerprintOperations.h
            if (gFp.cmdLock) {
                IOLockLock(gFp.cmdLock);
                if (!fpSessionActive() && !recovery.blocked() && gFp.appController) {
                    if (fpCommand(SHENG_FP_TA_TARGET_SENSOR, SHENG_FP_TA_SENSOR_CAPTURE_IMAGE, 0, &capStatus) == 0 &&
                        capStatus == 0) {
                        if (fpBio(SHENG_FP_TA_BIO_IDENTIFY, 0, &idStatus) == 0 && idStatus == 0) {
                            mflag = sheng_fp_get_le32(fpBuffer() + 48);
                            rawFid = sheng_fp_get_le32(fpBuffer() + 56);
                            if (mflag != 0u) {
                                uint32_t fid = rawFid;
                                // FPC1020 TA may omit fid when only 1 template is enrolled.
                                if (fid == 0u && singleFid != 0u) fid = singleFid;
                                if (fid != 0u) {
                                    matched = true;
                                    matchedFid = fid;
                                    updRc = fpBio(SHENG_FP_TA_BIO_IDENTIFY_UPDATE);
                                    if (updRc == 0) {
                                        updChanged = sheng_fp_get_le32(fpBuffer() + 16);
                                    }
                                }
                            }
                        }
                    }
                }
                IOLockUnlock(gFp.cmdLock);
            }

            const bool badCapture = (capStatus != 0) || (static_cast<uint32_t>(idStatus) == 0xf11fc064u);
            if (badCapture) needDeepSleep = true;

            // Deliver match result (or low-quality feedback) immediately while
            // finger is still on the sensor, matching real Apple Mesa hardware timing.
            if (badCapture) {
                notifyClients(proto.buildStatusNotification(FpMesa::kStatusCaptureLowQuality, bioTimestampUs()));
                IOLog("[fingerprint] AppleBiometricServices match ext=%d lowq capSt=%d idSt=%d\n",
                      req.extendEnroll ? 1 : 0, capStatus, idStatus);
            } else {
                uint8_t matchedUuid[16]{};
                bool verified = false;
                bool locked = false;
                bool acmGranted = false;
                IOLockLock(protoLock);
                if (matched && proto.findTemplate(matchedFid, matchedUuid)) {
                    verified = true;
                    proto.recordMatchSuccess();
                } else if (!req.extendEnroll) {
                    locked = proto.recordMatchFailure();
                }
                if (!req.extendEnroll && (verified || locked)) {
                    proto.match.active = false;
                    matchDone = true;
                }
                IOLockUnlock(protoLock);

                if (verified && req.acmContextLen > 0u) {
                    acmGranted = acm.grantBiometryMatched(req.acmContext, req.acmContextLen,
                                                          req.userId,
                                                          matchedUuid, catacombUuid, catacombHash);
                    if (acmGranted && !req.extendEnroll && &native_aks_bio_unlocked) {
                        int aksRc = native_aks_bio_unlocked();
                        IOLog("[fingerprint] acm-bridge: native_aks_bio_unlocked() -> %d\n", aksRc);
                    }
                }

                IOLockLock(protoLock);
                FpMesa::NotifyHeader hdr = proto.buildMatchNotification(
                    verified, req.userId, verified ? matchedUuid : nullptr,
                    verified, acmGranted, bioTimestampUs());
                IOLockUnlock(protoLock);
                notifyClients(hdr);
                IOLog("[fingerprint] AppleBiometricServices match ext=%d verified=%d acm=%d locked=%d capSt=%d idSt=%d mflag=%u fid=%u updRc=%d chg=%u\n",
                      req.extendEnroll ? 1 : 0, verified ? 1 : 0, acmGranted ? 1 : 0, locked ? 1 : 0,
                      capStatus, idStatus, mflag, matchedFid, updRc, updChanged);
            }

            // Wait for finger lift before reporting FingerOff.
            const uint64_t liftDeadline = nowMs() + 5000u;
            while (nowMs() < liftDeadline && !aborted) {
                if (__atomic_load_n(&cancelRequested, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&stopping, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&gFp.sleeping, __ATOMIC_ACQUIRE) != 0u) {
                    aborted = true;
                    break;
                }
                int32_t lost = 0;
                IOLockLock(gFp.cmdLock);
                const int rc = fpCommand(SHENG_FP_TA_TARGET_SENSOR, SHENG_FP_TA_SENSOR_CHECK_LOST, 0, &lost);
                IOLockUnlock(gFp.cmdLock);
                if (rc != 0 || lost == 1) break;
                IOSleep(20);
            }
            notifyClients(proto.buildStatusNotification(FpMesa::kStatusFingerOff, bioTimestampUs()));

            if (!matchDone && !aborted) IOSleep(badCapture ? 250 : 150);
        } while (!matchDone && !aborted && nowMs() < deadline);

        IOLockLock(protoLock);
        proto.match.active = false;
        IOLockUnlock(protoLock);
    }
}

void AppleBiometricServices::runNativeEnroll(const FpMesa::PendingEnroll &req) {
    if (!gFp.cmdLock) return;
    bool enrolling = false;
    bool aborted = false;
    uint32_t newFid = 0u;
    uint32_t ids[UNIXNU_FP_MAX_IDS]{};
    uint32_t count = 0u;

    // 1. Authorize FPC TA with a fresh KeyMint Gatekeeper HAT on dedicated native slot 10002.
    IOLockLock(gFp.cmdLock);
    if (!fpSessionActive() && !legacyClients && !recovery.blocked() &&
        gFp.appController && gFp.state.bio_state == ShengFpBioReady) {
        const int grc = fpBio(20, 1);
        if (grc != 0) {
            IOLog("[fingerprint] native enroll SET_ACTIVE_GROUP(1) rc=%d\n", grc);
        }
        if (!hasNativeSecret) {
            read_random(nativeSecret, sizeof(nativeSecret));
            hasNativeSecret = true;
        }
        UnixnuFpEnrollment enr{};
        memcpy(enr.secret, nativeSecret, sizeof(enr.secret));
        enr.record = nativeOwnerRecord;
        UnixnuFpOwnerRecord outRec{};
        int arc = FpOwner::authorize(enr, outRec, SHENG_GK_NATIVE_UID);
        zeroSensitive(&enr, sizeof(enr));
        if (arc == 0) {
            nativeOwnerRecord = outRec;
            const int brc = fpBio(SHENG_FP_TA_BIO_BEGIN_ENROLL);
            if (brc == 0) {
                enrolling = true;
                IOLog("[fingerprint] native enroll BEGIN_ENROLL ok uid=%u\n", req.userId);
            } else {
                IOLog("[fingerprint] native enroll BEGIN_ENROLL failed rc=%d\n", brc);
            }
        } else {
            IOLog("[fingerprint] AppleBiometricServices native enroll authorize rc=%d\n", arc);
        }
        zeroSensitive(&outRec, sizeof(outRec));
    }
    IOLockUnlock(gFp.cmdLock);

    if (!enrolling) {
        IOLockLock(protoLock);
        proto.enroll.active = false;
        IOLockUnlock(protoLock);
        return;
    }

    // 2. Capture finger touches until FPC TA reports remaining == 0.
    const uint64_t deadline = nowMs() + 120000u;
    unsigned touchCount = 0u;
    uint32_t totalSamples = 0u;
    uint32_t prevRem = 0xFFFFFFFFu;
    uint32_t lastProgressRaw = 0u;
    bool needDeepSleep = false;
    unsigned armFailCount = 0u;
    const char *exitReason = "timeout";
    while (enrolling && !aborted && nowMs() < deadline) {
        if (__atomic_load_n(&cancelRequested, __ATOMIC_ACQUIRE) != 0u) {
            exitReason = "cancel";
            aborted = true;
            break;
        }
        if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) != 0u ||
            __atomic_load_n(&gFp.sleeping, __ATOMIC_ACQUIRE) != 0u) {
            exitReason = "sleep_or_stop";
            aborted = true;
            break;
        }

        // Arm wakeup IRQ; reset capacitive baseline via DEEP_SLEEP after bad capture or idle re-arm.
        uint32_t startEdges = 0u;
        bool armed = false;
        int armRc = -1;
        IOLockLock(gFp.cmdLock);
        if (!fpSessionActive() && !recovery.blocked() && gFp.appController) {
            if (needDeepSleep) {
                (void)fpCommand(SHENG_FP_TA_TARGET_SENSOR, SHENG_FP_TA_SENSOR_DEEP_SLEEP);
                needDeepSleep = false;
            }
            armRc = fpCommand(SHENG_FP_TA_TARGET_SENSOR, SHENG_FP_TA_SENSOR_WAKEUP_SETUP);
            if (armRc == 0) {
                uint32_t level = 0u;
                if (hwIrqRead(&gFp, &level) == 0 && sheng_fp_observe_irq(&gFp.state, level, nowMs()))
                    syncStats();
                startEdges = gFp.state.irq_edges;
                armed = true;
                armFailCount = 0u;
            }
        }
        IOLockUnlock(gFp.cmdLock);
        if (!armed) {
            if (++armFailCount == 1u || (armFailCount % 20u) == 0u) {
                IOLog("[fingerprint] native enroll WAKEUP_SETUP failed rc=%d count=%u\n", armRc, armFailCount);
            }
            needDeepSleep = true;
            IOSleep(50);
            continue;
        }

        // Wait for touch; re-arm every 3s if idle to recover from FPC1020 capacitive baseline drift.
        bool touched = false;
        const uint64_t rearmAt = nowMs() + 3000u;
        while (!touched && !aborted && nowMs() < deadline && nowMs() < rearmAt) {
            if (__atomic_load_n(&cancelRequested, __ATOMIC_ACQUIRE) != 0u) {
                exitReason = "cancel";
                aborted = true;
                break;
            }
            if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&gFp.sleeping, __ATOMIC_ACQUIRE) != 0u) {
                exitReason = "sleep_or_stop";
                aborted = true;
                break;
            }
            IOLockLock(gFp.cmdLock);
            uint32_t level = 0u;
            if (hwIrqRead(&gFp, &level) == 0) {
                if (sheng_fp_observe_irq(&gFp.state, level, nowMs())) syncStats();
                if (level || gFp.state.irq_edges != startEdges) touched = true;
            }
            IOLockUnlock(gFp.cmdLock);
            if (!touched) IOSleep(15);
        }
        if (aborted) break;
        if (!touched) {
            if (nowMs() < deadline) {
                needDeepSleep = true;
                continue;
            }
            break;
        }

        notifyClients(proto.buildStatusNotification(FpMesa::kStatusFingerOn, bioTimestampUs()));
        IOSleep(60);

        bool done = false;
        ++touchCount;
        int capRc = -1;
        int32_t capStatus = -1;
        int enrRc = -1;
        int32_t enrStatus = -1;
        uint32_t remaining = 0xFFFFFFFFu;
        int endRc = -1;
        int idsRc = -1;

        IOLockLock(gFp.cmdLock);
        if (!fpSessionActive() && !recovery.blocked() && gFp.appController) {
            capRc = fpCommand(SHENG_FP_TA_TARGET_SENSOR, SHENG_FP_TA_SENSOR_CAPTURE_IMAGE, 0, &capStatus);
            if (capRc == 0 && capStatus == 0) {
                enrRc = fpBio(SHENG_FP_TA_BIO_ENROLL, 0, &enrStatus);
                if (enrRc == 0 && enrStatus >= 0) {
                    remaining = sheng_fp_get_le32(fpBuffer() + 16);
                    if (enrStatus == 0 && remaining == 0u) {
                        endRc = fpBio(SHENG_FP_TA_BIO_END_ENROLL);
                        if (endRc == 0) {
                            newFid = sheng_fp_get_le32(fpBuffer() + 16);
                            if (newFid != 0u) {
                                idsRc = readIds(ids, count);
                                if (idsRc == 0) {
                                    done = true;
                                    exitReason = "done";
                                } else {
                                    exitReason = "read_ids_failed";
                                }
                            } else {
                                exitReason = "zero_fid";
                            }
                        } else {
                            exitReason = "end_enroll_failed";
                        }
                        enrolling = false;
                    }
                }
            }
        }
        IOLockUnlock(gFp.cmdLock);

        // Deliver real-time progress or capture feedback to BiometricKit UI.
        uint64_t feedbackOrdinal = 0u;
        if (capRc != 0 || capStatus != 0) {
            feedbackOrdinal = FpMesa::kStatusCaptureLowQuality;
        } else if (enrRc == 0 && enrStatus >= 0) {
            if (done || (enrStatus == 0 && remaining == 0u)) {
                lastProgressRaw = 255u;
                feedbackOrdinal = FpMesa::kStatusEnrollProgressBase + 255u;
            } else if (totalSamples == 0u || remaining < prevRem) {
                if (totalSamples == 0u || remaining + 1u > totalSamples) {
                    totalSamples = remaining + 1u;
                }
                lastProgressRaw = FpMesa::enrollProgressRaw(totalSamples, remaining, lastProgressRaw);
                prevRem = remaining;
                feedbackOrdinal = FpMesa::kStatusEnrollProgressBase + lastProgressRaw;
            } else {
                feedbackOrdinal = FpMesa::kStatusCaptureNoNewInfo;
            }
        }
        if (feedbackOrdinal != 0u) {
            notifyClients(proto.buildStatusNotification(feedbackOrdinal, bioTimestampUs()));
        }

        IOLog("[fingerprint] native enroll touch #%u: capRc=%d capSt=%d enrRc=%d enrSt=%d rem=%u prog=%u endRc=%d fid=%u idsRc=%d cnt=%u\n",
              touchCount, capRc, capStatus, enrRc, enrStatus, remaining,
              static_cast<unsigned>(feedbackOrdinal), endRc, newFid, idsRc, count);

        // Wait for finger lift.
        const bool badCapture = (capRc != 0 || capStatus != 0);
        if (badCapture) needDeepSleep = true;
        const uint64_t liftDeadline = nowMs() + 5000u;
        while (nowMs() < liftDeadline && !aborted) {
            if (__atomic_load_n(&cancelRequested, __ATOMIC_ACQUIRE) != 0u) {
                exitReason = "cancel";
                aborted = true;
                break;
            }
            if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&gFp.sleeping, __ATOMIC_ACQUIRE) != 0u) {
                exitReason = "sleep_or_stop";
                aborted = true;
                break;
            }
            int32_t lost = 0;
            IOLockLock(gFp.cmdLock);
            const int rc = fpCommand(SHENG_FP_TA_TARGET_SENSOR, SHENG_FP_TA_SENSOR_CHECK_LOST, 0, &lost);
            IOLockUnlock(gFp.cmdLock);
            if (rc != 0 || lost == 1) break;
            IOSleep(20);
        }
        notifyClients(proto.buildStatusNotification(FpMesa::kStatusFingerOff, bioTimestampUs()));
        if (done) break;
        IOSleep(badCapture ? 250 : 150);
    }

    if (enrolling) {
        IOLockLock(gFp.cmdLock);
        if (!recovery.blocked() && gFp.appController) {
            (void)fpBio(SHENG_FP_TA_BIO_END_ENROLL);
        }
        IOLockUnlock(gFp.cmdLock);
    }

    IOLockLock(protoLock);
    proto.enroll.active = false;
    IOLockUnlock(protoLock);

    if (newFid != 0u && count > 0u) {
        onCatalogUpdated(req.userId, ids, count);
        uint8_t newUuid[16]{};
        IOLockLock(protoLock);
        const bool found = proto.findTemplate(newFid, newUuid);
        FpMesa::NotifyHeader ehdr = found ? proto.buildEnrollResultNotification(req.userId, newUuid, bioTimestampUs())
                                          : FpMesa::NotifyHeader{};
        IOLockUnlock(protoLock);
        if (found) {
            notifyClients(ehdr);
            IOLog("[fingerprint] AppleBiometricServices native enroll complete: uid=%u count=%u touches=%u\n",
                  req.userId, count, touchCount);
        }
    } else {
        IOLog("[fingerprint] AppleBiometricServices native enroll ended without identity: reason=%s touches=%u\n",
              exitReason, touchCount);
    }
}

bool AppleBiometricServicesUserClient::initWithTask(task_t owningTask, void *securityToken,
                                                    UInt32 type, OSDictionary *properties) {
    return IOUserClient::initWithTask(owningTask, securityToken, type, properties);
}

bool AppleBiometricServicesUserClient::start(IOService *provider) {
    if (!IOUserClient::start(provider)) return false;
    owner = OSDynamicCast(AppleBiometricServices, provider);
    return owner != nullptr;
}

void AppleBiometricServicesUserClient::stop(IOService *provider) {
    owner = nullptr;
    IOUserClient::stop(provider);
}

IOReturn AppleBiometricServicesUserClient::clientClose() {
    terminate();
    return kIOReturnSuccess;
}

IOReturn AppleBiometricServicesUserClient::externalMethod(uint32_t selector,
                                                          IOExternalMethodArguments *args,
                                                          IOExternalMethodDispatch *,
                                                          OSObject *, void *) {
    if (!owner || !args || selector != 0u) return kIOReturnBadArgument;

    static constexpr size_t kMaxOolBytes = sizeof(FpMesa::NativeCatacombBlobHeader) + UNIXNU_FP_MAX_BLOB;
    const void *inBuf = args->structureInput;
    size_t inSize = args->structureInputSize;
    void *inAlloc = nullptr;
    size_t inAllocSize = 0u;

    if (args->structureInputDescriptor != nullptr) {
        const IOByteCount descLen = args->structureInputDescriptor->getLength();
        if (descLen > kMaxOolBytes) {
            IOLog("[fingerprint] externalMethod OOL in too large: %llu > %zu\n",
                  static_cast<unsigned long long>(descLen), kMaxOolBytes);
            return kIOReturnBadArgument;
        }
        if (descLen > 0u) {
            inAllocSize = static_cast<size_t>(descLen);
            inAlloc = IOMallocData(inAllocSize);
            if (!inAlloc) return kIOReturnNoMemory;
            if (args->structureInputDescriptor->prepare(kIODirectionOut) != kIOReturnSuccess) {
                IOLog("[fingerprint] externalMethod OOL in prepare failed: len=%zu\n", inAllocSize);
                IOFreeData(inAlloc, inAllocSize);
                return kIOReturnVMError;
            }
            const IOByteCount nread = args->structureInputDescriptor->readBytes(0, inAlloc, inAllocSize);
            args->structureInputDescriptor->complete(kIODirectionOut);
            if (nread != inAllocSize) {
                IOLog("[fingerprint] externalMethod OOL in readBytes=%llu != %zu\n",
                      static_cast<unsigned long long>(nread), inAllocSize);
                IOFreeData(inAlloc, inAllocSize);
                return kIOReturnVMError;
            }
            inBuf = inAlloc;
            inSize = inAllocSize;
        }
    }

    void *outBuf = args->structureOutput;
    size_t outSize = args->structureOutputSize;
    void *outAlloc = nullptr;
    size_t outAllocSize = 0u;
    const bool useOutDesc = (args->structureOutputDescriptor != nullptr);
    if (useOutDesc) {
        const IOByteCount descLen = args->structureOutputDescriptor->getLength();
        if (descLen > kMaxOolBytes) {
            IOLog("[fingerprint] externalMethod OOL out too large: %llu > %zu\n",
                  static_cast<unsigned long long>(descLen), kMaxOolBytes);
            if (inAlloc) IOFreeData(inAlloc, inAllocSize);
            return kIOReturnBadArgument;
        }
        if (descLen > 0u) {
            outAllocSize = static_cast<size_t>(descLen);
            outAlloc = IOMallocData(outAllocSize);
            if (!outAlloc) {
                if (inAlloc) IOFreeData(inAlloc, inAllocSize);
                return kIOReturnNoMemory;
            }
            memset(outAlloc, 0, outAllocSize);
            outBuf = outAlloc;
            outSize = outAllocSize;
        } else {
            outSize = 0u;
        }
    }

    IOReturn ret = owner->handleCommand(inBuf, inSize, outBuf, &outSize);

    if (ret == kIOReturnSuccess) {
        if (useOutDesc) {
            if (outSize > 0u) {
                if (args->structureOutputDescriptor->prepare(kIODirectionIn) != kIOReturnSuccess) {
                    IOLog("[fingerprint] externalMethod OOL out prepare failed: outSize=%zu\n", outSize);
                    ret = kIOReturnVMError;
                } else {
                    const IOByteCount nwritten = args->structureOutputDescriptor->writeBytes(0, outAlloc, outSize);
                    args->structureOutputDescriptor->complete(kIODirectionIn);
                    if (nwritten != outSize) {
                        IOLog("[fingerprint] externalMethod OOL out writeBytes=%llu != %zu\n",
                              static_cast<unsigned long long>(nwritten), outSize);
                        ret = kIOReturnVMError;
                    }
                }
            }
            if (ret == kIOReturnSuccess) {
                args->structureOutputDescriptorSize = static_cast<uint32_t>(outSize);
            }
        } else {
            args->structureOutputSize = static_cast<uint32_t>(outSize);
        }
    }

    if (outAlloc) IOFreeData(outAlloc, outAllocSize);
    if (inAlloc) IOFreeData(inAlloc, inAllocSize);
    return ret;
}

void publishAppleBiometricServices() {
    if (gBioService) return;
    IOService *parent = IOService::getResourceService();
    if (!parent) return;
    auto *svc = OSTypeAlloc(AppleBiometricServices);
    if (!svc) return;
    if (svc->init()) {
        svc->setName("AppleBiometricServices");
        if (svc->attach(parent)) {
            if (svc->start(parent)) {
                gBioService = svc;
                return;
            }
            svc->detach(parent);
        }
    }
    svc->release();
    IOLog("[fingerprint] AppleBiometricServices publish failed\n");
}

void notifyAppleBiometricCatalog(uint32_t ownerUid, const uint32_t *ids, uint32_t count) {
    if (gBioService) gBioService->onCatalogUpdated(ownerUid, ids, count);
}
