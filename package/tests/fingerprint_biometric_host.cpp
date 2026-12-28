// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan/UBSan unit tests for package/FingerprintBiometricProtocol.h.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../FingerprintBiometricProtocol.h"

namespace {

static size_t packCmd(uint8_t *buf, uint16_t cmd, uint16_t version, uint16_t inVal,
                      const void *payload, size_t payloadLen) {
    FpMesa::CmdHeader hdr{};
    hdr.magic = FpMesa::kCmdMagic;
    hdr.cmd = cmd;
    hdr.version = version;
    hdr.inValue = inVal;
    memcpy(buf, &hdr, sizeof(hdr));
    if (payload && payloadLen) memcpy(buf + sizeof(hdr), payload, payloadLen);
    return sizeof(hdr) + payloadLen;
}

static void testEmptyCatalogAndDiscovery() {
    FpMesa::ProtocolState st;
    st.init();

    uint8_t in[128]{}, out[256]{};
    bool startMatch = false, cancelMatch = false;

    // 1. Protocol version
    uint32_t hostVer = 3u;
    size_t inLen = packCmd(in, FpMesa::kCmdGetCommProtocolVersion, 0, 0, &hostVer, sizeof(hostVer));
    size_t outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 4u);
    uint32_t devVer = 0;
    memcpy(&devVer, out, 4);
    assert(devVer == FpMesa::kCommProtocolVersion);

    // 2. Bio device list returns built-in Touch ID sensor (0x2C bytes)
    inLen = packCmd(in, FpMesa::kCmdGetBioDeviceList, 0, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == sizeof(FpMesa::BioDeviceEntry));
    FpMesa::BioDeviceEntry dev{};
    memcpy(&dev, out, sizeof(dev));
    assert(dev.type == 1u && dev.sensorType == 1u && dev.hwType == 6u);

    // 3. Sensor readiness (cmd 0x53 -> 1 byte = 1), wake time (cmd 0x4F -> 8 bytes),
    //    accessory info (cmd 0x54 -> 0x53 bytes), biometrickitd info (cmd 0x28 -> 0x17 bytes),
    //    last match event (cmd 0x4E -> 0x1D bytes), enabled for unlock (cmd 0x30 -> 1 byte = 0 when empty)
    inLen = packCmd(in, FpMesa::kCmdCheckSensorReadiness, 0, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 1u && out[0] == 1u);

    inLen = packCmd(in, FpMesa::kCmdGetLastWakeFromHibernation, 0, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 8u);

    inLen = packCmd(in, FpMesa::kCmdGetAccessoryInfo, 0, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 0x53u && out[0] == 0u);

    inLen = packCmd(in, FpMesa::kCmdGetBiometrickitdInfo, 0, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 0x17u);
    FpMesa::BiometrickitdInfoOut bioInfo{};
    memcpy(&bioInfo, out, sizeof(bioInfo));
    assert(bioInfo.maxTemplatesPerUser == FpMesa::kMaxIdentities);
    assert(bioInfo.maxUsers == FpMesa::kMaxUsers);
    assert(bioInfo.maxUsers == 1u);

    inLen = packCmd(in, FpMesa::kCmdGetSensorInfo, 0, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == sizeof(FpMesa::SensorInfoOut));
    FpMesa::SensorInfoOut sinfo{};
    memcpy(&sinfo, out, sizeof(sinfo));
    assert(sinfo.sensorType == 1u && sinfo.size == sizeof(FpMesa::SensorInfoOut));

    inLen = packCmd(in, FpMesa::kCmdGetModuleSerialNumber, 0, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen >= 18u && memcmp(out, "SHENGFPC1020000001", 18u) == 0);

    inLen = packCmd(in, FpMesa::kCmdGetProvisioningState, 0, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 4u);
    uint32_t provState = 0xDEADBEEFu;
    memcpy(&provState, out, 4);
    assert(provState == 0u);

    assert(FpMesa::cmdNeedsCatalog(FpMesa::kCmdGetCatacombState));
    assert(FpMesa::cmdNeedsCatalog(FpMesa::kCmdGetIdentitiesList));
    assert(!FpMesa::cmdNeedsCatalog(FpMesa::kCmdCheckSensorReadiness));
    assert(!FpMesa::cmdNeedsCatalog(FpMesa::kCmdGetBiometrickitdInfo));
    assert(!FpMesa::cmdNeedsCatalog(FpMesa::kCmdGetProvisioningState));

    inLen = packCmd(in, FpMesa::kCmdGetLastMatchEvent, 0, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 0x1Du);

    inLen = packCmd(in, FpMesa::kCmdGetEnabledForUnlock, 0, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 1u && out[0] == 0u);

    // Catacomb state when empty -> 0 bytes (multiple of 8 and 28)
    inLen = packCmd(in, FpMesa::kCmdGetCatacombState, 0, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 0u);

    // 4. Empty catalog -> SKS unavailable, templates invalid, match rejected
    uint32_t uid = 501u;
    inLen = packCmd(in, FpMesa::kCmdGetSKSLockState, 0, 0, &uid, sizeof(uid));
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    uint32_t sks = 0xDEADBEEFu;
    memcpy(&sks, out, 4);
    assert(sks == FpMesa::kSksUnavailable);

    FpMesa::MatchCommandIn mreq{};
    mreq.userId = 501u;
    mreq.acmContextLen = 16u;
    inLen = packCmd(in, FpMesa::kCmdMatch, 0, 0, &mreq, sizeof(mreq));
    outLen = 0;
    assert(st.handleCommand(in, inLen, nullptr, &outLen, &startMatch, &cancelMatch) != 0);
    assert(!startMatch);
}

static void testCatalogIdentitiesAndHashes() {
    FpMesa::ProtocolState st;
    st.init();

    const uint32_t ids[1] = {2968419362u};
    st.updateCatalog(501u, ids, 1u);

    uint8_t in[128]{}, out[256]{};
    bool startMatch = false, cancelMatch = false;
    uint32_t uid = 501u;

    // Identities list returns 1 * 0x14 bytes with deterministic UUID
    size_t inLen = packCmd(in, FpMesa::kCmdGetIdentitiesList, 0, 0, &uid, sizeof(uid));
    size_t outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == sizeof(FpMesa::IdentityEntry));
    FpMesa::IdentityEntry id0{};
    memcpy(&id0, out, sizeof(id0));
    assert(id0.userId == 501u);

    uint8_t expectedUuid[16]{};
    FpMesa::deriveIdentityUuid(501u, 2968419362u, expectedUuid);
    assert(memcmp(id0.uuid, expectedUuid, 16) == 0);

    // Other user gets empty list
    uint32_t otherUid = 502u;
    inLen = packCmd(in, FpMesa::kCmdGetIdentitiesList, 0, 0, &otherUid, sizeof(otherUid));
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 0u);

    // Catacomb hash is 33 bytes (1 + SHA-256)
    inLen = packCmd(in, FpMesa::kCmdGetCatacombHash, 0, 0, &uid, sizeof(uid));
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 33u && out[0] == 1u);

    // SKS healthy default
    inLen = packCmd(in, FpMesa::kCmdGetSKSLockState, 0, 0, &uid, sizeof(uid));
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    uint32_t sks = 0;
    memcpy(&sks, out, 4);
    assert(sks == FpMesa::kSksHealthyDefault);

    // Protected config & System protected config v2
    inLen = packCmd(in, FpMesa::kCmdGetProtectedConfig, 0, 0, &uid, sizeof(uid));
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == sizeof(FpMesa::ProtectedConfigOut));

    inLen = packCmd(in, FpMesa::kCmdGetSystemProtectedConfig, 2, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == sizeof(FpMesa::SystemProtectedConfigV2Out));

    // Simulate biometrickitd's exact buffer sizing from cmd 0x28 (maxUsers=1, maxTemplatesPerUser=5):
    // readCatacombState allocates (maxUsers + 1) * 8 = 16 bytes for cmd 0x3C,
    // maxUsers * 0x8c = 140 bytes for cmd 0x50, and maxTemplatesPerUser * 20 = 100 bytes for cmd 0x42.
    inLen = packCmd(in, FpMesa::kCmdGetCatacombState, 0, 0, nullptr, 0);
    outLen = (FpMesa::kMaxUsers + 1u) * sizeof(FpMesa::CatacombStateEntry);
    assert(outLen == 16u);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 2u * sizeof(FpMesa::CatacombStateEntry));
    FpMesa::CatacombStateEntry cs[2]{};
    memcpy(cs, out, sizeof(cs));
    assert(cs[0].userId == 0xFFFFFFFFu && cs[0].flags == (FpMesa::kCatacombPresent | FpMesa::kCatacombLoaded));
    assert(cs[1].userId == 501u && cs[1].flags == (FpMesa::kCatacombPresent | FpMesa::kCatacombLoaded));

    inLen = packCmd(in, FpMesa::kCmdGetCatacombGroupState, 0, 0, nullptr, 0);
    outLen = FpMesa::kMaxUsers * 0x8Cu;
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 2u * sizeof(FpMesa::CatacombGroupStateEntry));
    FpMesa::CatacombGroupStateEntry gs[2]{};
    memcpy(gs, out, sizeof(gs));
    assert(gs[0].userId == 0xFFFFFFFFu && gs[0].groupType == 1u &&
           gs[0].flags == (FpMesa::kCatacombPresent | FpMesa::kCatacombLoaded));
    assert(gs[1].userId == 501u && gs[1].groupType == 1u &&
           gs[1].flags == (FpMesa::kCatacombPresent | FpMesa::kCatacombLoaded));

    // Native enroll command (cmd 0x03) + enrollResult notification (0xE3FF8003, 20 bytes)
    bool startEnroll = false;
    FpMesa::EnrollCommandIn ereq{};
    ereq.userId = 501u;
    inLen = packCmd(in, FpMesa::kCmdEnroll, 1, 0, &ereq, sizeof(ereq));
    outLen = 0;
    assert(st.handleCommand(in, inLen, nullptr, &outLen, &startMatch, &cancelMatch, &startEnroll) == 0);
    assert(startEnroll && !startMatch && st.enroll.active && st.enroll.userId == 501u);

    FpMesa::NotifyHeader ehdr = st.buildEnrollResultNotification(501u, expectedUuid, 999999ULL);
    assert(ehdr.messageType == FpMesa::kNotifyEnrollResult);
    assert(ehdr.version == 1u && ehdr.dataSize == sizeof(FpMesa::IdentityEntry));
    uint8_t epulled[sizeof(FpMesa::IdentityEntry)]{};
    inLen = packCmd(in, FpMesa::kCmdRequestMessageData, 0, 0, &ehdr.messageId, sizeof(ehdr.messageId));
    outLen = sizeof(epulled);
    assert(st.handleCommand(in, inLen, epulled, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == sizeof(FpMesa::IdentityEntry));
    FpMesa::IdentityEntry eentry{};
    memcpy(&eentry, epulled, sizeof(eentry));
    assert(eentry.userId == 501u && memcmp(eentry.uuid, expectedUuid, 16) == 0);

    inLen = packCmd(in, FpMesa::kCmdCancel, 0, 0, nullptr, 0);
    outLen = 0;
    assert(st.handleCommand(in, inLen, nullptr, &outLen, &startMatch, &cancelMatch) == 0);
    assert(cancelMatch && !st.enroll.active);

    // Enroll progress scale (statusMessage = 100 + raw [0..255], BiometricKit percent = (raw * 100) / 255)
    uint32_t total = 26u;
    uint32_t lastRaw = 0u;
    for (uint32_t rem = 25u; rem > 0u; --rem) {
        uint32_t raw = FpMesa::enrollProgressRaw(total, rem, lastRaw);
        assert(raw >= lastRaw && raw >= 1u && raw <= 254u);
        uint64_t ord = FpMesa::kStatusEnrollProgressBase + raw;
        assert(ord >= 101u && ord <= 354u);
        lastRaw = raw;
    }
    // Unchanged rem never regresses
    assert(FpMesa::enrollProgressRaw(total, 14u, lastRaw) == lastRaw);
    // Completion maps to 255 -> statusMessage 355 -> 100%
    uint32_t doneRaw = FpMesa::enrollProgressRaw(total, 0u, lastRaw);
    assert(doneRaw == 255u);
    assert(((doneRaw * 100u) / 255u) == 100u);

    inLen = packCmd(in, FpMesa::kCmdGetEnabledForUnlock, 0, 0, nullptr, 0);
    outLen = sizeof(out);
    assert(st.handleCommand(in, inLen, out, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == 1u && out[0] == 1u);
}

static void testMatchQueueAndLockout() {
    FpMesa::ProtocolState st;
    st.init();
    const uint32_t ids[1] = {2968419362u};
    st.updateCatalog(501u, ids, 1u);

    uint8_t in[128]{};
    bool startMatch = false, cancelMatch = false;

    // Identity-scoped Match / ExtendEnroll (offset +0x08 holds userId=501 + uuid[16])
    FpMesa::MatchCommandIn extReq{};
    extReq.userId = 501u;
    extReq.acmContextLen = 501u; // IdentityEntry.userId at +0x08
    size_t inLen = packCmd(in, FpMesa::kCmdMatch, 0, 0, &extReq, sizeof(extReq));
    size_t outLen = 0;
    assert(st.handleCommand(in, inLen, nullptr, &outLen, &startMatch, &cancelMatch) == 0);
    assert(startMatch && !cancelMatch && st.match.active && st.match.extendEnroll && st.match.acmContextLen == 0u);

    // Reverse UUID -> template ID lookup (for kCmdRemoveIdentity)
    uint8_t lookupUuid[16]{};
    assert(st.findTemplate(2968419362u, lookupUuid));
    uint32_t foundFid = 0u;
    assert(st.findTemplateIdByUuid(lookupUuid, &foundFid) && foundFid == 2968419362u);

    // Accept valid match request with 32-byte ACM context
    FpMesa::MatchCommandIn req{};
    req.userId = 501u;
    req.acmContextLen = 32u;
    for (uint8_t i = 0; i < 32; ++i) req.acmContext[i] = uint8_t(0xA0u + i);
    inLen = packCmd(in, FpMesa::kCmdMatch, 0, 0, &req, sizeof(req));
    assert(st.handleCommand(in, inLen, nullptr, &outLen, &startMatch, &cancelMatch) == 0);
    assert(startMatch && !cancelMatch);
    assert(st.match.active && st.match.acmContextLen == 32u);
    assert(st.match.acmContext[0] == 0xA0u && st.match.acmContext[31] == 0xBFu);

    // Enqueue match result notification and pull via kCmdRequestMessageData (0x2B)
    uint8_t uuid[16]{};
    assert(st.findTemplate(2968419362u, uuid));
    FpMesa::NotifyHeader hdr = st.buildMatchNotification(true, 501u, uuid, true, true, 123456ULL);
    assert(hdr.messageId != 0u);
    assert(hdr.messageType == FpMesa::kNotifyMatchResult);
    assert(hdr.dataSize == FpMesa::kMatchResultV1Size);

    uint8_t pulled[FpMesa::kMatchResultV1Size]{};
    inLen = packCmd(in, FpMesa::kCmdRequestMessageData, 0, 0, &hdr.messageId, sizeof(hdr.messageId));
    outLen = sizeof(pulled);
    assert(st.handleCommand(in, inLen, pulled, &outLen, &startMatch, &cancelMatch) == 0);
    assert(outLen == FpMesa::kMatchResultV1Size);
    uint32_t outUid = 0, outFlags = 0;
    memcpy(&outUid, pulled + 0x00, 4);
    memcpy(&outFlags, pulled + 0x14, 4);
    assert(outUid == 501u);
    assert(memcmp(pulled + 0x04, uuid, 16) == 0);
    assert(outFlags == (FpMesa::kMatchFlagUnlocked | FpMesa::kMatchFlagCredentialAdded));

    // Second pull of same messageId must fail (consumed once)
    outLen = sizeof(pulled);
    assert(st.handleCommand(in, inLen, pulled, &outLen, &startMatch, &cancelMatch) != 0);

    // Cancel clears active match and requests 0x42 OperationCanceled notification
    bool notifyCanceled = false;
    inLen = packCmd(in, FpMesa::kCmdCancel, 0, 0, nullptr, 0);
    outLen = 0;
    assert(st.handleCommand(in, inLen, nullptr, &outLen, &startMatch, &cancelMatch, nullptr, &notifyCanceled) == 0);
    assert(cancelMatch && notifyCanceled && !st.match.active && st.match.acmContextLen == 0u);

    // Second cancel while idle must NOT emit a spurious 0x42
    inLen = packCmd(in, FpMesa::kCmdCancel, 0, 0, nullptr, 0);
    outLen = 0;
    assert(st.handleCommand(in, inLen, nullptr, &outLen, &startMatch, &cancelMatch, nullptr, &notifyCanceled) == 0);
    assert(cancelMatch && !notifyCanceled);

    // PresenceDetect (0x26) followed by Cancel (0x0C) must emit 0x42 so ExtendEnroll pops fdet
    inLen = packCmd(in, FpMesa::kCmdPresenceDetect, 1, 0, nullptr, 0);
    outLen = 0;
    assert(st.handleCommand(in, inLen, nullptr, &outLen, &startMatch, &cancelMatch, nullptr, &notifyCanceled) == 0);
    assert(st.presenceDetectActive && !startMatch && !cancelMatch && !notifyCanceled);

    inLen = packCmd(in, FpMesa::kCmdCancel, 1, 0, nullptr, 0);
    outLen = 0;
    assert(st.handleCommand(in, inLen, nullptr, &outLen, &startMatch, &cancelMatch, nullptr, &notifyCanceled) == 0);
    assert(cancelMatch && notifyCanceled && !st.presenceDetectActive);
    FpMesa::NotifyHeader chdr = st.buildStatusNotification(FpMesa::kStatusOperationCanceled, 123456ULL);
    assert(chdr.messageType == FpMesa::kNotifyStatus && chdr.ordinal == 0x42u && chdr.dataSize == 0u);

    // 5 consecutive failures trigger bio lockout -> match rejected until unlocked
    for (uint32_t i = 0; i < FpMesa::kMaxConsecutiveFailures - 1u; ++i) {
        assert(!st.recordMatchFailure());
        assert(st.sksLockState(501u) == FpMesa::kSksHealthyDefault);
    }
    assert(st.recordMatchFailure());
    assert(st.sksLockState(501u) == FpMesa::kSksBioLockout);
    inLen = packCmd(in, FpMesa::kCmdMatch, 0, 0, &req, sizeof(req));
    assert(st.handleCommand(in, inLen, nullptr, &outLen, &startMatch, &cancelMatch) != 0);
}

} // namespace

int main() {
    testEmptyCatalogAndDiscovery();
    testCatalogIdentitiesAndHashes();
    testMatchQueueAndLockout();
    printf("fingerprint_biometric_host: all checks passed\n");
    return 0;
}
