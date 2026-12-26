// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included by FingerprintProbe.cpp. Every operation below runs under cmdLock.
// No client buffer survives a control callback. Only encrypted DB chunks cross the ABI.
enum FpPhase { Import, Begin, Touch, Lift, Settle, Export, Done };
struct FpSession {
    FpCtlClient *owner;
    UnixnuFpRequest request;
    FpPhase phase;
    uint64_t deadline, next;
    uint32_t cursor, total, edges;
    bool checking, enrolling, transfer;
};
static FpSession session;
static unsigned legacyClients;

static uint8_t *fpBuffer() { return static_cast<uint8_t *>(gFp.qseeCmd.va); }

static int fpCommand(uint32_t target, uint32_t command, uint32_t parameter = 0,
                     int32_t *result = nullptr)
{
    uint8_t *b = fpBuffer();
    const uint32_t size = sheng_fp_pack_ta_cmd(b, gFp.qseeCmd.size, target, command, 128);
    if (!size) return EIO;
    sheng_fp_put_le32(b + 16, parameter);
    int32_t status = -1;
    if (sendTaCmdLocked(size, status)) return EIO;
    if (result) *result = status;
    return !result && status ? EIO : 0;
}

static int finishTransfer()
{
    if (!session.transfer) return 0;
    session.transfer = false;
    return fpCommand(SHENG_FP_TA_TARGET_DB, 15);
}

static void closeSession()
{
    (void)finishTransfer();
    session = {};
}

static int startTransfer(bool loading, uint32_t size)
{
    if (!size || size > UNIXNU_FP_MAX_BLOB) return EINVAL;
    if (fpCommand(SHENG_FP_TA_TARGET_DB, 15)) return EIO;
    session.transfer = true;
    session.phase = loading ? Import : Export;
    session.cursor = 0;
    session.total = size;
    uint8_t *b = fpBuffer();
    sheng_fp_pack_ta_cmd(b, gFp.qseeCmd.size, SHENG_FP_TA_TARGET_DB, 14, 128);
    sheng_fp_put_le32(b + 24, loading);
    sheng_fp_put_le32(b + 28, size);
    int32_t status = -1;
    return sendTaCmdLocked(128, status) || status ? EIO : 0;
}

static int transferChunk(bool loading, UnixnuFpChunk *chunk)
{
    if (!session.transfer || session.phase != (loading ? Import : Export)) return EINVAL;
    const uint32_t left = session.total - session.cursor;
    const uint32_t n = left < sizeof(chunk->bytes) ? left : sizeof(chunk->bytes);
    if (loading && (chunk->offset != session.cursor || chunk->length != n)) return EINVAL;
    uint8_t *b = fpBuffer();
    uint32_t size = n + 32 < 128 ? 128 : n + 32;
    if (!sheng_fp_pack_ta_cmd(b, gFp.qseeCmd.size, SHENG_FP_TA_TARGET_DB,
                               loading ? 17 : 16, size)) return EMSGSIZE;
    sheng_fp_put_le32(b + 20, n);
    if (loading) memcpy(b + 24, chunk->bytes, n);
    int32_t remaining = -1;
    if (sendTaCmdLocked(size, remaining) || remaining != (int32_t)(left - n)) return EIO;
    if (!loading) {
        memset(chunk, 0, sizeof(*chunk));
        chunk->offset = session.cursor;
        chunk->length = n;
        memcpy(chunk->bytes, b + 24, n);
    }
    session.cursor += n;
    session.deadline = nowMs() + 30000;
    if (n != left) return 0;
    session.phase = loading ? Begin : Done;
    return finishTransfer();
}

static int fpBio(uint32_t cmd, uint32_t arg = 0, int32_t *status = nullptr)
{
    return fpCommand(SHENG_FP_TA_TARGET_BIO, cmd, arg, status);
}

static int publishChange(UnixnuFpEvent &ev)
{
    if (fpCommand(SHENG_FP_TA_TARGET_DB, SHENG_FP_TA_DB_GET_WRAPPED_SIZE)) return EIO;
    ev.blob_size = sheng_fp_get_le32(fpBuffer() + 20);
    session.deadline = nowMs() + 30000;
    return startTransfer(false, ev.blob_size);
}

static int armTouch()
{
    if (!session.enrolling) {
        if (fpBio(SHENG_FP_TA_BIO_BEGIN_IDENTIFY)) return EIO;
    }
    session.edges = gFp.state.irq_edges;
    if (fpCommand(SHENG_FP_TA_TARGET_SENSOR, SHENG_FP_TA_SENSOR_WAKEUP_SETUP)) return EIO;
    session.phase = Touch;
    session.deadline = nowMs() + session.request.timeout_ms;
    return 0;
}

static int beginEnrollment()
{
    if (fpBio(SHENG_FP_TA_BIO_BEGIN_ENROLL)) return EIO;
    session.enrolling = true;
    return armTouch();
}

static int beginOperation(UnixnuFpEvent &ev)
{
    const auto &req = session.request;
    // FPC uses a single device-owner group. No caller-selected GID.
    if (fpBio(20, 1) || fpBio(8, UNIXNU_FP_MAX_IDS)) return EIO;
    const uint32_t count = sheng_fp_get_le32(fpBuffer() + 16);
    if (count > UNIXNU_FP_MAX_IDS) return EOVERFLOW;
    if (!req.blob_size && count) return EBUSY; // never adopt stale in-memory templates
    if (req.operation == UnixnuFpList) {
        ev.kind = UnixnuFpListed;
        ev.count = count;
        for (uint32_t i = 0; i < count; ++i)
            ev.ids[i] = sheng_fp_get_le32(fpBuffer() + 24 + 4 * i);
        session.phase = Done;
        return 0;
    }
    if (req.operation == UnixnuFpDelete) {
        bool found = false;
        for (uint32_t i = 0; i < count; ++i)
            if (sheng_fp_get_le32(fpBuffer() + 24 + 4 * i) == req.fid) found = true;
        if (!found) return ENOENT;
        if (fpBio(SHENG_FP_TA_BIO_DELETE_FP, req.fid)) return EIO;
        ev.kind = UnixnuFpDeleted;
        ev.fid = req.fid;
        return publishChange(ev);
    }
    if (req.operation == UnixnuFpEnroll) {
        if (!count) return beginEnrollment();
        session.checking = true;
    } else if (!count) return ENOENT;
    return armTouch();
}

static int stepOperation(UnixnuFpEvent &ev)
{
    if (session.phase == Begin) return beginOperation(ev);
    int32_t status = -1;
    if (session.phase == Lift) {
        if (fpCommand(SHENG_FP_TA_TARGET_SENSOR, SHENG_FP_TA_SENSOR_CHECK_LOST, 0, &status)
            || (status != 0 && status != 1)) return EIO;
        if (status == 1) {
            ev.kind = UnixnuFpLifted;
            session.phase = Settle;
            session.next = nowMs() + 150;
            session.deadline = nowMs() + session.request.timeout_ms;
        }
        return 0;
    }
    if (session.phase == Settle) {
        if (nowMs() < session.next) return 0;
        return session.enrolling ? armTouch() : beginEnrollment();
    }
    if (session.phase != Touch) return EINVAL;
    uint32_t level = 0;
    if (hwIrqRead(&gFp, &level)) return EIO;
    if (sheng_fp_observe_irq(&gFp.state, level, nowMs())) syncStats();
    if (!level && session.edges == gFp.state.irq_edges) return 0;
    if (fpCommand(SHENG_FP_TA_TARGET_SENSOR, SHENG_FP_TA_SENSOR_CAPTURE_IMAGE, 0, &status)) return EIO;
    session.phase = Lift;
    session.deadline = nowMs() + session.request.timeout_ms;
    if (status) {
        if (!session.enrolling) return EAGAIN;
        ev.kind = UnixnuFpRetry;
        return 0;
    }
    if (session.enrolling) {
        if (fpBio(SHENG_FP_TA_BIO_ENROLL, 0, &status) || status < 0) return EIO;
        ev.remaining = sheng_fp_get_le32(fpBuffer() + 16);
        ev.kind = UnixnuFpProgress;
        if (status || ev.remaining) return 0;
        if (fpBio(SHENG_FP_TA_BIO_END_ENROLL)) return EIO;
        ev.fid = sheng_fp_get_le32(fpBuffer() + 16);
        if (!ev.fid) return EIO;
        ev.kind = UnixnuFpEnrolled;
        return publishChange(ev);
    }
    if (fpBio(SHENG_FP_TA_BIO_IDENTIFY)) return EIO;
    uint32_t matched = sheng_fp_get_le32(fpBuffer() + 48);
    if (matched > 1) return EIO;
    if (session.checking) {
        if (matched) return EEXIST;
        session.checking = false;
        ev.kind = UnixnuFpRetry;
        return 0;
    }
    session.phase = Done;
    ev.kind = UnixnuFpNoMatch;
    if (!matched) return 0;
    ev.fid = sheng_fp_get_le32(fpBuffer() + 56);
    if (!ev.fid) return EIO;
    ev.kind = UnixnuFpMatched;
    if (!fpBio(SHENG_FP_TA_BIO_IDENTIFY_UPDATE) && sheng_fp_get_le32(fpBuffer() + 16) == 1)
        return publishChange(ev);
    return 0;
}

static int sessionControl(FpCtlClient *client, int opt, void *data)
{
    if (!client) return EINVAL;
    if (opt == UNIXNU_FP_OPEN) {
        if (session.owner || legacyClients > (client->legacy ? 1u : 0u)) return EBUSY;
        UnixnuFpRequest req;
        memcpy(&req, data, sizeof req);
        if (!unixnu_fp_valid_request(&req)) return EINVAL;
        if (gFp.state.bio_state != ShengFpBioReady || !fpBuffer() || gFp.qseeCmd.size < 4096) return ENXIO;
        if (req.operation == UnixnuFpEnroll && !gFp.state.auth_key_synced) return EACCES;
        session.owner = client;
        session.request = req;
        session.deadline = nowMs() + 30000;
        session.phase = Begin;
        if (req.blob_size) return startTransfer(true, req.blob_size);
        return 0;
    }
    if (session.owner != client) return ECANCELED;
    if (opt == UNIXNU_FP_CANCEL) { closeSession(); return 0; }
    if (opt == UNIXNU_FP_NEXT) {
        auto *ev = static_cast<UnixnuFpEvent *>(data);
        memset(ev, 0, sizeof(*ev));
        return stepOperation(*ev);
    }
    return transferChunk(opt == UNIXNU_FP_IMPORT, static_cast<UnixnuFpChunk *>(data));
}

static void expireSession()
{
    if (session.owner && nowMs() >= session.deadline) closeSession();
}

static int dispatchSession(void *unit, int opt, void *data)
{
    if (!gFp.cmdLock) return ENXIO;
    IOLockLock(gFp.cmdLock);
    auto *client = static_cast<FpCtlClient *>(unit);
    bool expired = session.owner && session.owner == client && nowMs() >= session.deadline;
    expireSession();
    int rc = expired ? ETIMEDOUT : __atomic_load_n(&gFp.sleeping, __ATOMIC_ACQUIRE)
        ? ECANCELED : sessionControl(client, opt, data);
    if (rc && session.owner == client && opt != UNIXNU_FP_OPEN) closeSession();
    if (rc && opt == UNIXNU_FP_OPEN && session.owner == client && session.transfer && rc != EBUSY)
        closeSession();
    IOLockUnlock(gFp.cmdLock);
    return rc;
}

// An active legacy command stream retains its old semantics until socket close.
static bool claimLegacy(void *unit)
{
    if (!unit || !gFp.cmdLock) return false;
    auto *client = static_cast<FpCtlClient *>(unit);
    IOLockLock(gFp.cmdLock);
    bool allowed = !session.owner;
    if (allowed && !client->legacy) { client->legacy = true; ++legacyClients; }
    IOLockUnlock(gFp.cmdLock);
    return allowed;
}
