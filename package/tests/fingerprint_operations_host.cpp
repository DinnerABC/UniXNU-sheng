// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exercise the actual session implementation with a deterministic command transport.
#include <cassert>
#define IOLog(...) ((void)0)
#include <cerrno>
#include "../ShengFingerprint.h"
struct FpCtlClient { bool legacy; };
static uint8_t memory[4096];
static struct {
    ShengFpState state;
    struct { void *va; unsigned size; } qseeCmd;
    int cmdLock, sleeping;
} gFp;
static uint64_t clockMs;
static bool added, ignoreDelete;
static unsigned templates, matched, balance, irq, returnedId = 7;
static uint64_t nowMs() { return clockMs; }
static int hwIrqRead(void *, uint32_t *v) { *v = irq; return 0; }
static void syncStats() {}
static void IOLockLock(int) {}
static void IOLockUnlock(int) {}
static int sendTaCmdLocked(uint32_t, int32_t &status)
{
    unsigned target = sheng_fp_get_le32(memory), cmd = sheng_fp_get_le32(memory + 4);
    status = 0;
    if (target == SHENG_FP_TA_TARGET_DB) {
        if (cmd == 6) sheng_fp_put_le32(memory + 20, 4070);
        if (cmd == 14) balance = sheng_fp_get_le32(memory + 28);
        if (cmd == 16 || cmd == 17) {
            balance -= sheng_fp_get_le32(memory + 20);
            status = balance;
        }
    } else if (target == SHENG_FP_TA_TARGET_BIO) {
        if (cmd == 8) {
            sheng_fp_put_le32(memory + 16, templates);
            sheng_fp_put_le32(memory + 24, added ? 8 : 7);
            sheng_fp_put_le32(memory + 28, 9);
        }
        if (cmd == SHENG_FP_TA_BIO_IDENTIFY) {
            sheng_fp_put_le32(memory + 48, matched);
            sheng_fp_put_le32(memory + 56, returnedId);
        }
        if (cmd == SHENG_FP_TA_BIO_END_ENROLL) {
            added = true; ++templates; sheng_fp_put_le32(memory + 16, 8);
        }
        if (cmd == SHENG_FP_TA_BIO_DELETE_FP && !ignoreDelete) --templates;
    }
    return 0;
}
#include <cstdlib>
static void *IOMallocData(size_t n) { return malloc(n); }
static void IOFreeData(void *p, size_t) { free(p); }
static void zeroSensitive(void *p, size_t n) { memset(p, 0, n); }
static int sendKmCmdLocked(const uint8_t *, uint32_t, uint8_t *, uint32_t, uint32_t &) { return -1; }
#include "../FingerprintOperations.h"

int main()
{
    gFp.cmdLock = 1;
    gFp.qseeCmd = {memory, sizeof memory};
    gFp.state.bio_state = ShengFpBioReady;
    FpCtlClient a{}, b{};
    UnixnuFpRequest req = {UnixnuFpEnroll, 1000, 0, 0};
    UnixnuFpEvent ev{};
    UnixnuFpChunk chunk{};
    auto open = [&]{return dispatchSession(&a, UNIXNU_FP_OPEN, &req);};
    auto next = [&]{return dispatchSession(&a, UNIXNU_FP_NEXT, &ev);};
    auto cancel = [&]{assert(!dispatchSession(&a, UNIXNU_FP_CANCEL, nullptr));};
    assert(open() == EACCES);
    gFp.state.auth_key_synced = 1;
    UnixnuFpEnrollment input{};
    input.request = req;
    input.request.blob_size = 6;
    assert(dispatchSession(&a, UNIXNU_FP_OPEN_ENROLL, &input) == EINVAL && !session.owner);
    input.record.length = 129;
    assert(dispatchSession(&a, UNIXNU_FP_OPEN_ENROLL, &input) == EINVAL);
    input.record.length = 32;
    assert(dispatchSession(&a, UNIXNU_FP_OPEN_ENROLL, &input) == EIO && !session.owner);
    uint8_t response[64] = {0}, hat[69] = {};
    uint8_t fields[] = {0xa7,4,7,11,0,12,1,13,2,14,1,15,3,16,0x58,32};
    memcpy(response + 8, fields, sizeof fields);
    response[4] = sizeof fields + 32;
    assert(!FpOwner::parse(response, sizeof response, nullptr, 7, hat));
    assert(FpOwner::parse(response, sizeof response, nullptr, 8, hat) == EACCES);
    assert(FpOwner::parse(response, sizeof response - 9, nullptr, 7, hat) == EPROTO);
    assert(!open() && !claimLegacy(&b));
    assert(dispatchSession(&b, UNIXNU_FP_OPEN, &req) == EBUSY);
    assert(dispatchSession(&b, UNIXNU_FP_CANCEL, nullptr) == ECANCELED);
    assert(!next() && !ev.kind);
    clockMs += 1001;
    assert(next() == ETIMEDOUT && !session.owner);
    // Reload the unchanged owner database after the aborted enrollment.
    added = false; templates = 0;
    irq = 1;
    auto capture = [&]{
        assert(!next() && session.phase == Capture);
        clockMs += 60;
        return next();
    };
    assert(!open() && !next() && !capture() && ev.kind == UnixnuFpEnrolled && ev.fid == 8);
    assert(!dispatchSession(&a, UNIXNU_FP_EXPORT, &chunk) && chunk.length == 4064);
    assert(!dispatchSession(&a, UNIXNU_FP_EXPORT, &chunk) && chunk.length == 6 && !balance);
    cancel();
    req.blob_size = 6;
    added = false;
    templates = matched = 1;
    assert(!open() && dispatchSession(&a, UNIXNU_FP_IMPORT, &chunk) == EINVAL);
    assert(!session.owner && !session.transfer);
    chunk.offset = 0;
    auto load = [&]{
        assert(!open() && !dispatchSession(&a, UNIXNU_FP_IMPORT, &chunk));
        return next();
    };
    assert(!load() && capture() == EEXIST);
    req.operation = UnixnuFpIdentify;
    assert(!load() && !capture() && ev.kind == UnixnuFpMatched && ev.fid == 7);
    cancel();
    returnedId = 0;
    assert(!load() && !capture() && ev.kind == UnixnuFpMatched && ev.fid == 7);
    cancel();
    templates = 2;
    assert(!load() && capture() == EPROTO);
    templates = 1;
    returnedId = 42;
    assert(!load() && capture() == EPROTO);
    matched = 2;
    assert(!load() && !capture() && ev.kind == UnixnuFpNoMatch && !ev.fid);
    cancel();
    req.operation = UnixnuFpDelete;
    req.fid = 8;
    assert(load() == ENOENT);
    req.fid = 7;
    ignoreDelete = true;
    assert(load() == EPROTO && !session.owner);
    ignoreDelete = false;
    assert(!load() && ev.kind == UnixnuFpDeleted && ev.blob_size == 4070);
    cancel();
    assert(claimLegacy(&b) && open() == EBUSY);
}
