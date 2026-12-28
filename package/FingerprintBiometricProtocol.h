// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C++17 Mesa BiometricKit wire protocol codec and state machine for
// macOS 27.3 (26C5035r) stock /usr/libexec/biometrickitd <-> kernel
// AppleBiometricServices middleware. Free of IOKit/XNU headers so host
// ASan/UBSan tests exercise every command, struct size, and state transition.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace FpMesa {

static constexpr uint16_t kCmdMagic = 0x4D42u; // 'BM'
static constexpr uint32_t kCommProtocolVersion = 2u;
static constexpr uint32_t kMaxIdentities = 5u;
static constexpr uint32_t kMaxUsers = 1u; // single-owner catalog (ownerUid)
static constexpr uint32_t kMaxAcmContextLen = 32u;
static constexpr uint32_t kMaxConsecutiveFailures = 5u;
static constexpr size_t kMatchResultV1Size = 0xC70u;
static constexpr size_t kNotifyHeaderSize = 0x28u;
static constexpr size_t kInlineNotifyMaxBytes = 0x3Fu;
static constexpr uint32_t kIoKitMessageBiometric = 0xE3FF8000u;

// Mesa command IDs sent by stock biometrickitd (26C5035r) via IOConnectCallStructMethod(0).
enum CmdId : uint16_t {
    kCmdGetCommProtocolVersion   = 0x01u,
    kCmdResetSensor              = 0x02u,
    kCmdEnroll                   = 0x03u,
    kCmdMatch                    = 0x04u,
    kCmdCancel                   = 0x0Cu,
    kCmdRemoveIdentity           = 0x0Du,
    kCmdGetMaxIdentityCount      = 0x0Fu,
    kCmdGetProvisioningState     = 0x10u,
    kCmdGetModuleSerialNumber    = 0x22u,
    kCmdPresenceDetect           = 0x26u,
    kCmdGetSKSLockState          = 0x27u,
    kCmdGetBiometrickitdInfo     = 0x28u,
    kCmdRequestMessageData       = 0x2Bu,
    kCmdGetProtectedConfig       = 0x2Eu,
    kCmdSetProtectedConfig       = 0x2Fu,
    kCmdGetEnabledForUnlock      = 0x30u,
    kCmdNoCatacomb               = 0x31u,
    kCmdGetTemplatesValidity     = 0x32u,
    kCmdGetSensorInfo            = 0x35u,
    kCmdGetCatacombUUID          = 0x38u,
    kCmdDropUnlockToken          = 0x39u,
    kCmdGetCatacombHash          = 0x3Au,
    kCmdGetCatacombState         = 0x3Cu,
    kCmdPrepareSaveCatacomb      = 0x3Du,
    kCmdCompleteSaveCatacomb     = 0x3Eu,
    kCmdConfirmSaveCatacomb      = 0x3Fu,
    kCmdLoadCatacomb             = 0x40u,
    kCmdGetMaxIdentityCountUser  = 0x41u,
    kCmdGetIdentitiesList        = 0x42u,
    kCmdGetSystemProtectedConfig = 0x43u,
    kCmdSetSystemProtectedConfig = 0x44u,
    kCmdRemoveUserData           = 0x48u,
    kCmdForceBioLockout          = 0x49u,
    kCmdSaveBioLockoutRecord     = 0x4Au,
    kCmdLoadBioLockoutRecord     = 0x4Bu,
    kCmdIsXARTAvailable          = 0x4Cu,
    kCmdGetLastMatchEvent        = 0x4Eu,
    kCmdGetLastWakeFromHibernation = 0x4Fu,
    kCmdGetCatacombGroupState    = 0x50u,
    kCmdGetBioDeviceList         = 0x52u,
    kCmdCheckSensorReadiness     = 0x53u,
    kCmdGetAccessoryInfo         = 0x54u,
};

// Notification messageType values dispatched by biometrickitd serviceStatus:version:ordinal:data:timestamp:.
enum NotifyType : uint32_t {
    kNotifyStatus       = 0xE3FF8001u,
    kNotifyMatchResult  = 0xE3FF8002u,
    kNotifyEnrollResult = 0xE3FF8003u,
};

// Status ordinals carried by kNotifyStatus (0xE3FF8001).
enum StatusOrdinal : uint64_t {
    kStatusFingerOn             = 0x3Fu, // 63
    kStatusFingerOff            = 0x40u, // 64
    kStatusOperationCanceled    = 0x42u, // 66 -> triggers biometrickitd switchToNextBioOperation:
    kStatusTemplateListUpdated  = 0x49u, // 73
    kStatusCaptureLowQuality    = 0x56u, // 86 -> BKFingerprintCaptureErrorLowQuality
    kStatusCaptureNoNewInfo     = 0x58u, // 88 -> BKFingerprintCaptureErrorNoNewInfo
    kStatusEnrollProgressBase   = 0x64u, // 100 + raw [0..255], percent = (raw * 100) / 255
};

// Map FPC TA remaining sample count into Mesa's 0..255 enroll progress scale
// (statusMessage = 100 + raw; BiometricKit computes ((status - 100) * 100) / 255).
static inline uint32_t enrollProgressRaw(uint32_t totalSamples, uint32_t remaining,
                                         uint32_t lastRaw) {
    if (remaining == 0u) return 255u;
    if (totalSamples == 0u || remaining >= totalSamples) {
        return lastRaw > 0u ? lastRaw : 1u;
    }
    uint32_t raw = ((totalSamples - remaining) * 255u) / totalSamples;
    if (raw == 0u) raw = 1u;
    if (raw >= 255u) raw = 254u;
    return raw > lastRaw ? raw : lastRaw;
}

// SKS lockout bitmask returned by kCmdGetSKSLockState (0x27).
enum SksLockState : uint32_t {
    kSksUnavailable     = 0x000u,
    kSksPasscodeLockout = 0x002u,
    kSksBioLockout      = 0x004u,
    kSksUnlockAvailable = 0x008u,
    kSksBeforeFirstUnlock = 0x010u,
    kSksApplePayAvailable = 0x200u,
    kSksHealthyDefault  = 0x208u,
};

// Catacomb state flags returned by kCmdGetCatacombState (0x3C).
enum CatacombStateFlags : uint32_t {
    kCatacombPresent = 0x1u,
    kCatacombLoaded  = 0x2u,
};

// Match result flags at offset +0x14 in MesaMatchResultV1.
enum MatchResultFlags : uint32_t {
    kMatchFlagPreArm           = 1u << 4, // 0x010
    kMatchFlagUnlocked         = 1u << 5, // 0x020 BKMatchDetailUnlocked
    kMatchFlagCredentialAdded  = 1u << 6, // 0x040 BKMatchDetailCredentialAdded
    kMatchFlagHomeButton       = 1u << 7, // 0x080
    kMatchFlagResultIgnored    = 1u << 9, // 0x200
};

struct __attribute__((packed)) CmdHeader {
    uint16_t magic;
    uint16_t cmd;
    uint16_t version;
    uint16_t inValue;
};
static_assert(sizeof(CmdHeader) == 8, "Mesa CmdHeader must be 8 bytes");

struct __attribute__((packed)) BioDeviceEntry {
    uint32_t type;              // 1 = Touch ID
    uint8_t  uuid[16];          // all-zero for built-in sensor
    uint32_t sensorType;        // 1 = built-in
    uint8_t  accessoryUuid[16]; // all-zero for built-in sensor
    uint32_t hwType;            // 6 = Mesa built-in
};
static_assert(sizeof(BioDeviceEntry) == 0x2C, "BioDeviceEntry must be 0x2C bytes");

struct __attribute__((packed)) IdentityEntry {
    uint32_t userId;
    uint8_t  uuid[16];
};
static_assert(sizeof(IdentityEntry) == 0x14, "IdentityEntry must be 0x14 bytes");

struct __attribute__((packed)) CatacombStateEntry {
    uint32_t userId; // 0xFFFFFFFF = master component, else user UID
    uint32_t flags;  // kCatacombPresent | kCatacombLoaded
};
static_assert(sizeof(CatacombStateEntry) == 0x08, "CatacombStateEntry must be 8 bytes");

struct __attribute__((packed)) CatacombGroupStateEntry {
    uint32_t userId;         // 0xFFFFFFFF = master component, else user UID
    uint32_t groupType;      // 1 = built-in Touch ID
    uint8_t  groupUuid[16];  // all-zero for built-in
    uint32_t flags;
};
static_assert(sizeof(CatacombGroupStateEntry) == 0x1C, "CatacombGroupStateEntry must be 28 bytes");

struct __attribute__((packed)) SensorInfoOut {
    uint32_t sensorType;     // 1 = built-in Touch ID
    uint32_t size;           // must equal sizeof(SensorInfoOut) == 12
    uint32_t flags;
};
static_assert(sizeof(SensorInfoOut) == 0x0C, "SensorInfoOut must be 12 bytes");

struct __attribute__((packed)) EnrollCommandIn {
    uint32_t flags;
    uint32_t userId;
    uint8_t  credentialSet[40];
};
static_assert(sizeof(EnrollCommandIn) == 0x30, "EnrollCommandIn must be 48 bytes");

static constexpr uint32_t kNativeCatacombMagic = 0x43504653u; // 'SFPC'
static constexpr uint32_t kNativeCatacombVersion = 1u;

struct __attribute__((packed)) NativeCatacombBlobHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t ownerUid;
    uint32_t qteeBlobSize;
    uint32_t ownerRecordLen;
    uint8_t  secret[32];
    uint8_t  ownerRecord[128];
};
static_assert(sizeof(NativeCatacombBlobHeader) == 180u, "NativeCatacombBlobHeader must be 180 bytes");

struct __attribute__((packed)) BiometrickitdInfoOut {
    uint32_t maxTemplatesPerUser;
    uint32_t maxUsers;
    uint8_t  reserved[15];
};
static_assert(sizeof(BiometrickitdInfoOut) == 0x17, "BiometrickitdInfoOut must be 0x17 bytes");

static inline bool cmdNeedsCatalog(uint16_t cmd) {
    switch (cmd) {
    case kCmdGetCatacombState:
    case kCmdGetCatacombGroupState:
    case kCmdGetIdentitiesList:
    case kCmdGetTemplatesValidity:
    case kCmdGetCatacombHash:
    case kCmdGetEnabledForUnlock:
    case kCmdGetSKSLockState:
    case kCmdGetProtectedConfig:
    case kCmdGetSystemProtectedConfig:
        return true;
    default:
        return false;
    }
}

struct __attribute__((packed)) MatchCommandIn {
    uint32_t flags;
    uint32_t userId;
    uint32_t acmContextLen;
    uint8_t  acmContext[32];
    uint8_t  reserved[24];
};
static_assert(sizeof(MatchCommandIn) == 0x44, "MatchCommandIn must be 0x44 bytes");

struct __attribute__((packed)) ProtectedConfigOut {
    uint32_t setUnlockEnabled;
    uint32_t setIdentificationEnabled;
    uint32_t setLoginEnabled;
    uint32_t setApplePayEnabled;
    uint32_t effUnlockEnabled;
    uint32_t effIdentificationEnabled;
    uint32_t effLoginEnabled;
    uint32_t effApplePayEnabled;
};
static_assert(sizeof(ProtectedConfigOut) == 0x20, "ProtectedConfigOut must be 0x20 bytes");

struct __attribute__((packed)) SystemProtectedConfigV2Out {
    uint32_t biometryEnabled;
    uint32_t reserved0;
    uint32_t reserved1;
    uint32_t unlockEnabled;
    uint32_t identificationEnabled;
    uint32_t loginEnabled;
    uint32_t unlockTokenMaxLifetime;
    uint32_t periocularEnabled;
    uint32_t bioUnlockEnabled;
};
static_assert(sizeof(SystemProtectedConfigV2Out) == 0x24, "SystemProtectedConfigV2Out must be 0x24 bytes");

struct __attribute__((packed)) SystemProtectedConfigV1Out {
    uint32_t biometryEnabled;
    uint32_t reserved0;
    uint32_t reserved1;
    uint32_t unlockEnabled;
    uint32_t identificationEnabled;
    uint32_t loginEnabled;
    uint32_t unlockTokenMaxLifetime;
};
static_assert(sizeof(SystemProtectedConfigV1Out) == 0x1C, "SystemProtectedConfigV1Out must be 0x1C bytes");

struct __attribute__((packed)) NotifyHeader {
    uint64_t messageId;    // 0 if inline (<= 0x3F total), else non-zero lookup key for cmd 0x2B
    uint32_t messageType;  // 0xE3FF8001 / 0xE3FF8002
    uint32_t version;      // 1
    uint64_t timestamp;
    uint64_t ordinal;
    uint64_t dataSize;
};
static_assert(sizeof(NotifyHeader) == kNotifyHeaderSize, "NotifyHeader must be 0x28 bytes");

// Minimal self-contained SHA-256 for deterministic identity UUIDs and catacomb hash.
struct Sha256 {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buf[64];
    size_t   buflen;

    static inline uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

    void init() {
        state[0] = 0x6a09e667u; state[1] = 0xbb67ae85u;
        state[2] = 0x3c6ef372u; state[3] = 0xa54ff53au;
        state[4] = 0x510e527fu; state[5] = 0x9b05688cu;
        state[6] = 0x1f83d9abu; state[7] = 0x5be0cd19u;
        bitlen = 0;
        buflen = 0;
    }

    void transform(const uint8_t block[64]) {
        static constexpr uint32_t k[64] = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u,
        };
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t(block[i * 4]) << 24) | (uint32_t(block[i * 4 + 1]) << 16) |
                   (uint32_t(block[i * 4 + 2]) << 8) | uint32_t(block[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
        uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = h + s1 + ch + k[i] + w[i];
            uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = s0 + maj;
            h = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        state[0] += a; state[1] += b; state[2] += c; state[3] += d;
        state[4] += e; state[5] += f; state[6] += g; state[7] += h;
    }

    void update(const void *data, size_t len) {
        const uint8_t *p = static_cast<const uint8_t *>(data);
        for (size_t i = 0; i < len; ++i) {
            buf[buflen++] = p[i];
            if (buflen == 64) {
                transform(buf);
                bitlen += 512;
                buflen = 0;
            }
        }
    }

    void finish(uint8_t out[32]) {
        bitlen += uint64_t(buflen) * 8u;
        buf[buflen++] = 0x80u;
        if (buflen > 56) {
            while (buflen < 64) buf[buflen++] = 0;
            transform(buf);
            buflen = 0;
        }
        while (buflen < 56) buf[buflen++] = 0;
        for (int i = 7; i >= 0; --i) buf[buflen++] = uint8_t((bitlen >> (i * 8)) & 0xFFu);
        transform(buf);
        for (int i = 0; i < 8; ++i) {
            out[i * 4 + 0] = uint8_t((state[i] >> 24) & 0xFFu);
            out[i * 4 + 1] = uint8_t((state[i] >> 16) & 0xFFu);
            out[i * 4 + 2] = uint8_t((state[i] >> 8) & 0xFFu);
            out[i * 4 + 3] = uint8_t(state[i] & 0xFFu);
        }
    }
};

static inline void deriveIdentityUuid(uint32_t userId, uint32_t templateId, uint8_t out[16]) {
    Sha256 h;
    h.init();
    static constexpr char kTag[] = "org.unixnu.sheng.fp.identity.v1";
    h.update(kTag, sizeof(kTag) - 1);
    h.update(&userId, sizeof(userId));
    h.update(&templateId, sizeof(templateId));
    uint8_t digest[32];
    h.finish(digest);
    memcpy(out, digest, 16);
    out[6] = uint8_t((out[6] & 0x0Fu) | 0x50u); // RFC 4122 v5
    out[8] = uint8_t((out[8] & 0x3Fu) | 0x80u);
}

static inline void deriveCatacombUuid(uint32_t userId, uint8_t out[16]) {
    Sha256 h;
    h.init();
    static constexpr char kTag[] = "org.unixnu.sheng.fp.catacomb.v1";
    h.update(kTag, sizeof(kTag) - 1);
    h.update(&userId, sizeof(userId));
    uint8_t digest[32];
    h.finish(digest);
    memcpy(out, digest, 16);
    out[6] = uint8_t((out[6] & 0x0Fu) | 0x50u);
    out[8] = uint8_t((out[8] & 0x3Fu) | 0x80u);
}

struct PendingMatch {
    bool     active;
    bool     extendEnroll;
    uint32_t flags;
    uint32_t userId;
    uint32_t acmContextLen;
    uint8_t  acmContext[kMaxAcmContextLen];
};

struct PendingEnroll {
    bool     active;
    uint32_t flags;
    uint32_t userId;
};

// Ring buffer of large (> 0x3F bytes) notification payloads fetched via kCmdRequestMessageData (0x2B).
struct MessageQueue {
    static constexpr size_t kSlots = 4u;
    struct Slot {
        uint64_t id;
        size_t   size;
        uint8_t  data[kMatchResultV1Size];
    };
    uint64_t nextId;
    size_t   head;
    Slot     slots[kSlots];

    void reset() {
        nextId = 1u;
        head = 0u;
        memset(slots, 0, sizeof(slots));
    }

    uint64_t enqueue(const void *payload, size_t size) {
        if (!payload || !size || size > sizeof(slots[0].data)) return 0u;
        Slot &s = slots[head % kSlots];
        head = (head + 1u) % kSlots;
        uint64_t id = nextId++;
        if (nextId == 0u) nextId = 1u;
        s.id = id;
        s.size = size;
        memcpy(s.data, payload, size);
        return id;
    }

    bool pull(uint64_t id, void *outBuf, size_t *ioSize) {
        if (!id || !outBuf || !ioSize) return false;
        for (size_t i = 0; i < kSlots; ++i) {
            if (slots[i].id == id) {
                if (*ioSize < slots[i].size) return false;
                memcpy(outBuf, slots[i].data, slots[i].size);
                *ioSize = slots[i].size;
                slots[i].id = 0u;
                slots[i].size = 0u;
                return true;
            }
        }
        return false;
    }
};

struct ProtocolState {
    uint32_t ownerUid;
    uint32_t count;
    uint32_t templateIds[kMaxIdentities];
    uint8_t  identityUuids[kMaxIdentities][16];
    uint8_t  catacombUuid[16];
    uint8_t  catacombHash[32];
    bool     catalogLoaded;
    bool     bioLockout;
    bool     unlockTokenDropped;
    bool     presenceDetectActive;
    uint32_t consecutiveFailures;
    PendingMatch match;
    PendingEnroll enroll;
    MessageQueue queue;

    void init() {
        memset(this, 0, sizeof(*this));
        ownerUid = 501u;
        deriveCatacombUuid(ownerUid, catacombUuid);
        queue.reset();
    }

    void updateCatalog(uint32_t uid, const uint32_t *ids, uint32_t n) {
        ownerUid = uid ? uid : 501u;
        if (n > kMaxIdentities) n = kMaxIdentities;
        count = n;
        for (uint32_t i = 0; i < count; ++i) {
            templateIds[i] = ids[i];
            deriveIdentityUuid(ownerUid, ids[i], identityUuids[i]);
        }
        deriveCatacombUuid(ownerUid, catacombUuid);
        Sha256 h;
        h.init();
        h.update(catacombUuid, 16);
        for (uint32_t i = 0; i < count; ++i) h.update(identityUuids[i], 16);
        h.finish(catacombHash);
        catalogLoaded = true;
    }

    bool findTemplate(uint32_t templateId, uint8_t outUuid[16]) const {
        if (!catalogLoaded) return false;
        for (uint32_t i = 0; i < count; ++i) {
            if (templateIds[i] == templateId) {
                if (outUuid) memcpy(outUuid, identityUuids[i], 16);
                return true;
            }
        }
        return false;
    }

    bool findTemplateIdByUuid(const uint8_t uuid[16], uint32_t *outFid) const {
        if (!uuid || !outFid) return false;
        for (uint32_t i = 0; i < count; ++i) {
            if (memcmp(identityUuids[i], uuid, 16) == 0) {
                *outFid = templateIds[i];
                return true;
            }
        }
        return false;
    }

    uint32_t sksLockState(uint32_t uid) const {
        if (!catalogLoaded || count == 0u || (uid != 0u && uid != ownerUid)) {
            return kSksUnavailable;
        }
        if (bioLockout) return kSksBioLockout;
        if (unlockTokenDropped) return kSksBeforeFirstUnlock;
        return kSksHealthyDefault;
    }

    bool recordMatchSuccess() {
        consecutiveFailures = 0u;
        bioLockout = false;
        unlockTokenDropped = false;
        return true;
    }

    bool recordMatchFailure() {
        if (consecutiveFailures < kMaxConsecutiveFailures) ++consecutiveFailures;
        if (consecutiveFailures >= kMaxConsecutiveFailures) bioLockout = true;
        return bioLockout;
    }

    // Build a v1 match result payload (0xC70 bytes) and enqueue it for kCmdRequestMessageData.
    NotifyHeader buildMatchNotification(bool matched, uint32_t matchedUid,
                                        const uint8_t matchedUuid[16],
                                        bool unlocked, bool credentialAdded,
                                        uint64_t timestamp) {
        uint8_t buf[kMatchResultV1Size];
        memset(buf, 0, sizeof(buf));
        if (matched && matchedUuid) {
            memcpy(buf + 0x00, &matchedUid, 4);
            memcpy(buf + 0x04, matchedUuid, 16);
            uint32_t flags = 0u;
            if (unlocked) flags |= kMatchFlagUnlocked;
            if (credentialAdded) flags |= kMatchFlagCredentialAdded;
            memcpy(buf + 0x14, &flags, 4);
        } else {
            uint32_t noMatch = 0xFFFFFFFFu;
            memcpy(buf + 0x00, &noMatch, 4);
            uint32_t flags = bioLockout ? 1u : 0u;
            memcpy(buf + 0x14, &flags, 4);
        }
        uint64_t msgId = queue.enqueue(buf, sizeof(buf));
        NotifyHeader hdr{};
        hdr.messageId = msgId;
        hdr.messageType = kNotifyMatchResult;
        hdr.version = 1u;
        hdr.timestamp = timestamp;
        hdr.ordinal = 0u;
        hdr.dataSize = sizeof(buf);
        return hdr;
    }

    NotifyHeader buildStatusNotification(uint64_t ordinal, uint64_t timestamp) const {
        NotifyHeader hdr{};
        hdr.messageId = 0u; // inline (0x28 <= 0x3F)
        hdr.messageType = kNotifyStatus;
        hdr.version = 1u;
        hdr.timestamp = timestamp;
        hdr.ordinal = ordinal;
        hdr.dataSize = 0u;
        return hdr;
    }

    // Build an enroll completion notification (0xE3FF8003, v1, 20-byte IdentityEntry).
    NotifyHeader buildEnrollResultNotification(uint32_t userId, const uint8_t uuid[16],
                                               uint64_t timestamp) {
        IdentityEntry entry{};
        entry.userId = userId;
        if (uuid) memcpy(entry.uuid, uuid, 16);
        uint64_t msgId = queue.enqueue(&entry, sizeof(entry));
        NotifyHeader hdr{};
        hdr.messageId = msgId;
        hdr.messageType = kNotifyEnrollResult;
        hdr.version = 1u;
        hdr.timestamp = timestamp;
        hdr.ordinal = 0u;
        hdr.dataSize = static_cast<uint32_t>(sizeof(entry));
        return hdr;
    }

    // Handle a synchronous Mesa command from biometrickitd.
    // Returns 0 (kIOReturnSuccess) or a negative/non-zero error code.
    // Sets *outStartMatch = true when kCmdMatch succeeds and the caller should arm the sensor.
    // Sets *outCancelMatch = true when kCmdCancel is received.
    // Sets *outStartEnroll = true when kCmdEnroll succeeds and the caller should run QTEE enroll.
    // Sets *outNotifyCanceled = true when kCmdCancel terminates an active Enroll/Match/PresenceDetect
    // so the caller emits kStatusOperationCanceled (0x42) and biometrickitd pops activeBioOpsQueue[0].
    int handleCommand(const void *inBuf, size_t inSize, void *outBuf, size_t *ioOutSize,
                      bool *outStartMatch, bool *outCancelMatch,
                      bool *outStartEnroll = nullptr,
                      bool *outNotifyCanceled = nullptr) {
        if (outStartMatch) *outStartMatch = false;
        if (outCancelMatch) *outCancelMatch = false;
        if (outStartEnroll) *outStartEnroll = false;
        if (outNotifyCanceled) *outNotifyCanceled = false;
        if (!inBuf || inSize < sizeof(CmdHeader)) return -1;

        CmdHeader hdr{};
        memcpy(&hdr, inBuf, sizeof(hdr));
        if (hdr.magic != kCmdMagic) return -1;
        const uint8_t *payload = static_cast<const uint8_t *>(inBuf) + sizeof(CmdHeader);
        const size_t payloadLen = inSize - sizeof(CmdHeader);
        const size_t outCap = ioOutSize ? *ioOutSize : 0u;
        auto writeOut = [&](const void *src, size_t n) -> int {
            if (!ioOutSize) return -1;
            if (n > 0u && (!outBuf || outCap < n)) return -2;
            if (n > 0u) memcpy(outBuf, src, n);
            *ioOutSize = n;
            return 0;
        };

        switch (hdr.cmd) {
        case kCmdGetCommProtocolVersion: {
            uint32_t ver = kCommProtocolVersion;
            return writeOut(&ver, sizeof(ver));
        }
        case kCmdGetBioDeviceList: {
            BioDeviceEntry dev{};
            dev.type = 1u;
            dev.sensorType = 1u;
            dev.hwType = 6u;
            return writeOut(&dev, sizeof(dev));
        }
        case kCmdGetIdentitiesList: {
            uint32_t uid = 0u;
            if (payloadLen >= 4u) memcpy(&uid, payload, 4u);
            if (!catalogLoaded || count == 0u || (uid != 0u && uid != ownerUid)) {
                if (ioOutSize) *ioOutSize = 0u;
                return 0;
            }
            IdentityEntry entries[kMaxIdentities]{};
            for (uint32_t i = 0; i < count; ++i) {
                entries[i].userId = ownerUid;
                memcpy(entries[i].uuid, identityUuids[i], 16);
            }
            return writeOut(entries, count * sizeof(IdentityEntry));
        }
        case kCmdGetCatacombState: {
            if (!catalogLoaded || count == 0u) {
                if (ioOutSize) *ioOutSize = 0u;
                return 0;
            }
            CatacombStateEntry entries[2]{};
            entries[0].userId = 0xFFFFFFFFu;
            entries[0].flags = kCatacombPresent | kCatacombLoaded;
            entries[1].userId = ownerUid;
            entries[1].flags = kCatacombPresent | kCatacombLoaded;
            return writeOut(entries, sizeof(entries));
        }
        case kCmdGetCatacombGroupState: {
            if (!catalogLoaded || count == 0u) {
                if (ioOutSize) *ioOutSize = 0u;
                return 0;
            }
            CatacombGroupStateEntry entries[2]{};
            entries[0].userId = 0xFFFFFFFFu;
            entries[0].groupType = 1u;
            entries[0].flags = kCatacombPresent | kCatacombLoaded;
            entries[1].userId = ownerUid;
            entries[1].groupType = 1u;
            entries[1].flags = kCatacombPresent | kCatacombLoaded;
            return writeOut(entries, sizeof(entries));
        }
        case kCmdGetSensorInfo: {
            SensorInfoOut info{};
            info.sensorType = 1u;
            info.size = static_cast<uint32_t>(sizeof(info));
            info.flags = 0u;
            return writeOut(&info, sizeof(info));
        }
        case kCmdCheckSensorReadiness: {
            uint8_t ready = 1u;
            return writeOut(&ready, sizeof(ready));
        }
        case kCmdGetEnabledForUnlock: {
            uint8_t enabled = (catalogLoaded && count > 0u) ? 1u : 0u;
            return writeOut(&enabled, sizeof(enabled));
        }
        case kCmdGetLastWakeFromHibernation: {
            uint64_t wakeTime = 0u;
            return writeOut(&wakeTime, sizeof(wakeTime));
        }
        case kCmdGetAccessoryInfo: {
            uint8_t info[0x53]{};
            return writeOut(info, sizeof(info));
        }
        case kCmdGetCatacombUUID: {
            return writeOut(catacombUuid, sizeof(catacombUuid));
        }
        case kCmdGetCatacombHash: {
            uint8_t out[33]{};
            out[0] = (catalogLoaded && count > 0u) ? 1u : 0u;
            memcpy(out + 1, catacombHash, 32);
            return writeOut(out, sizeof(out));
        }
        case kCmdGetTemplatesValidity: {
            uint8_t valid = (catalogLoaded && count > 0u) ? 1u : 0u;
            return writeOut(&valid, sizeof(valid));
        }
        case kCmdGetSKSLockState: {
            uint32_t uid = 0u;
            if (payloadLen >= 4u) memcpy(&uid, payload, 4u);
            uint32_t state = sksLockState(uid);
            return writeOut(&state, sizeof(state));
        }
        case kCmdGetProtectedConfig: {
            ProtectedConfigOut cfg{};
            const uint32_t en = (catalogLoaded && count > 0u) ? 1u : 0u;
            cfg.setUnlockEnabled = en;
            cfg.setIdentificationEnabled = en;
            cfg.setLoginEnabled = en;
            cfg.setApplePayEnabled = 0u;
            cfg.effUnlockEnabled = en;
            cfg.effIdentificationEnabled = en;
            cfg.effLoginEnabled = en;
            cfg.effApplePayEnabled = 0u;
            return writeOut(&cfg, sizeof(cfg));
        }
        case kCmdGetSystemProtectedConfig: {
            const uint32_t en = (catalogLoaded && count > 0u) ? 1u : 0u;
            if (hdr.version >= 2u || outCap >= sizeof(SystemProtectedConfigV2Out)) {
                SystemProtectedConfigV2Out cfg{};
                cfg.biometryEnabled = en;
                cfg.unlockEnabled = en;
                cfg.identificationEnabled = en;
                cfg.loginEnabled = en;
                cfg.unlockTokenMaxLifetime = 172800u;
                cfg.bioUnlockEnabled = en;
                return writeOut(&cfg, sizeof(cfg));
            }
            SystemProtectedConfigV1Out cfg{};
            cfg.biometryEnabled = en;
            cfg.unlockEnabled = en;
            cfg.identificationEnabled = en;
            cfg.loginEnabled = en;
            cfg.unlockTokenMaxLifetime = 172800u;
            return writeOut(&cfg, sizeof(cfg));
        }
        case kCmdGetMaxIdentityCount:
        case kCmdGetMaxIdentityCountUser: {
            uint32_t maxIds = kMaxIdentities;
            return writeOut(&maxIds, sizeof(maxIds));
        }
        case kCmdGetProvisioningState: {
            // Report honest non-Apple-SEP-MSRk state (0); do not fake provisioned
            // to bypass biometrickitd's loadMSRkData security check.
            uint32_t state = 0u;
            return writeOut(&state, sizeof(state));
        }
        case kCmdGetModuleSerialNumber: {
            static constexpr char kSerial[18] = {
                'S','H','E','N','G','F','P','C','1','0','2','0','0','0','0','0','0','1'
            };
            return writeOut(kSerial, sizeof(kSerial));
        }
        case kCmdIsXARTAvailable: {
            uint8_t avail = 0u;
            return writeOut(&avail, sizeof(avail));
        }
        case kCmdGetBiometrickitdInfo: {
            BiometrickitdInfoOut info{};
            info.maxTemplatesPerUser = kMaxIdentities;
            info.maxUsers = kMaxUsers;
            return writeOut(&info, sizeof(info));
        }
        case kCmdGetLastMatchEvent: {
            uint8_t empty[0x1D]{};
            return writeOut(empty, sizeof(empty));
        }
        case kCmdMatch: {
            if (payloadLen < sizeof(MatchCommandIn)) return -1;
            if (!catalogLoaded || count == 0u || bioLockout) return -3;
            MatchCommandIn req{};
            memcpy(&req, payload, sizeof(req));
            match.active = true;
            enroll.active = false;
            presenceDetectActive = false;
            match.flags = req.flags;
            match.userId = req.userId ? req.userId : ownerUid;
            memset(match.acmContext, 0, sizeof(match.acmContext));
            if (req.acmContextLen <= kMaxAcmContextLen) {
                // Standard Match with optional externalized ACM context (0..32 bytes).
                match.extendEnroll = false;
                match.acmContextLen = req.acmContextLen;
                if (req.acmContextLen > 0u) {
                    memcpy(match.acmContext, req.acmContext, req.acmContextLen);
                }
            } else {
                // Identity-scoped Match / ExtendEnroll (biometrickitd packs 20-byte
                // IdentityEntry { userId, uuid[16] } at offset +0x08 instead of acmContextLen).
                match.extendEnroll = true;
                match.acmContextLen = 0u;
            }
            if (outStartMatch) *outStartMatch = true;
            if (ioOutSize) *ioOutSize = 0u;
            return 0;
        }
        case kCmdEnroll: {
            if (payloadLen < sizeof(EnrollCommandIn)) return -1;
            if (count >= kMaxIdentities) return -3;
            EnrollCommandIn req{};
            memcpy(&req, payload, sizeof(req));
            match.active = false;
            enroll.active = true;
            presenceDetectActive = false;
            enroll.flags = req.flags;
            enroll.userId = req.userId ? req.userId : ownerUid;
            if (outStartEnroll) *outStartEnroll = true;
            if (ioOutSize) *ioOutSize = 0u;
            return 0;
        }
        case kCmdPresenceDetect: {
            match.active = false;
            enroll.active = false;
            presenceDetectActive = true;
            if (ioOutSize) *ioOutSize = 0u;
            return 0;
        }
        case kCmdCancel: {
            const bool hadActive = match.active || enroll.active || presenceDetectActive;
            match.active = false;
            enroll.active = false;
            presenceDetectActive = false;
            memset(match.acmContext, 0, sizeof(match.acmContext));
            match.acmContextLen = 0u;
            if (outCancelMatch) *outCancelMatch = true;
            if (outNotifyCanceled) *outNotifyCanceled = hadActive;
            if (ioOutSize) *ioOutSize = 0u;
            return 0;
        }
        case kCmdRequestMessageData: {
            if (payloadLen < sizeof(uint64_t) || !outBuf || !ioOutSize) return -1;
            uint64_t msgId = 0u;
            memcpy(&msgId, payload, sizeof(msgId));
            return queue.pull(msgId, outBuf, ioOutSize) ? 0 : -4;
        }
        case kCmdDropUnlockToken: {
            unlockTokenDropped = true;
            if (ioOutSize) *ioOutSize = 0u;
            return 0;
        }
        case kCmdForceBioLockout: {
            bioLockout = true;
            if (ioOutSize) *ioOutSize = 0u;
            return 0;
        }
        case kCmdResetSensor:
        case kCmdLoadCatacomb:
        case kCmdNoCatacomb:
        case kCmdLoadBioLockoutRecord:
        case kCmdSetProtectedConfig:
        case kCmdSetSystemProtectedConfig: {
            if (ioOutSize) *ioOutSize = 0u;
            return 0;
        }
        default:
            if (ioOutSize) *ioOutSize = 0u;
            return 0;
        }
    }
};

} // namespace FpMesa
