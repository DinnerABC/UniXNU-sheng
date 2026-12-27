// SPDX-License-Identifier: BSD-2-Clause-Patent
// In-kernel bridge between AppleBiometricServices (sheng FPC1020 QTEE) and
// stock com.apple.driver.AppleCredentialManager (26C5035r, acm_fastsim=1 KE[0]).
//
// Design:
// - Keeps 100% of Apple's official AppleCredentialManager (DER ACLs, policy
//   verification, timestamps, max-age, keybag, passcode, TRM).
// - Verifies runtime vtable + __DATA permission table invariants before
//   enabling bit 59 (0x0800000000000000, kernel-only ACMSecContextAddCredential)
//   for kACMCredentialTypeBiometryMatched (index 3) and Env var 6
//   (kACMEnvironmentVariableBiometryType). Userland (0x00000000ffffffff) remains
//   strictly blocked from both.
// - If the OS build / table invariants do not match 26C5035r, cleanly disables
//   itself without writing to ACM memory.
#pragma once

#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <stdint.h>
#include <string.h>

namespace FpAcmBridge {

// Verified offsets from __ZTV22AppleCredentialManager + 0x10 (vtable pointer stored in instance)
// in macOS 27.3 26C5035r prelinked kernel.macho:
//   __ZTV22AppleCredentialManager                          = 0xfffffff00800a9f0 (+0x10 = 0xfffffff00800aa00)
//   _Cred_GetPermissions table                             = 0xfffffff00cb1a4b0
//   _Env slot table (stride 0x98, slot 6 @ +0x390)         = 0xfffffff00cb17528
//   _ACMKernContextCreateWithExternalForm                  = 0xfffffff00905f1c0
//   AppleCredentialManager::ACMSecContextAddCredential     = 0xfffffff009046938
//   AppleCredentialManager::ACMSecContextDelete            = 0xfffffff009046808
//   _Env_SetVariable                                       = 0xfffffff00901b370
static constexpr uint64_t kRefVtablePtr         = 0xfffffff00800aa00ULL;
static constexpr int64_t  kDeltaCredTable       = (int64_t)(0xfffffff00cb1a4b0ULL - kRefVtablePtr);
static constexpr int64_t  kDeltaEnvSlot6        = (int64_t)(0xfffffff00cb178b8ULL - kRefVtablePtr);
static constexpr int64_t  kDeltaCreateExtForm   = (int64_t)(0xfffffff00905f1c0ULL - kRefVtablePtr);
static constexpr int64_t  kDeltaAddCredential   = (int64_t)(0xfffffff009046938ULL - kRefVtablePtr);
static constexpr int64_t  kDeltaDeleteContext   = (int64_t)(0xfffffff009046808ULL - kRefVtablePtr);
static constexpr int64_t  kDeltaEnvSetVariable  = (int64_t)(0xfffffff00901b370ULL - kRefVtablePtr);

static constexpr uint64_t kExpectedSepBioMask   = 0x0002090000000000ULL;
static constexpr uint64_t kKernelCallerBit59    = 0x0800000000000000ULL;
static constexpr uint64_t kEnvInternalMask      = 0x2000000000000000ULL;

// __ACMCredential header (0x20 bytes) + ACMCredentialDataBiometryMatched (0x134 bytes).
struct __attribute__((packed)) AcmBioMatchedPayload {
    uint32_t flags;             // +0x00: bit 2 (0x04) = Touch ID (Mesa)
    uint8_t  identityUuid[16];  // +0x04
    uint8_t  catacombUuid[16];  // +0x14
    uint8_t  dbHash[32];        // +0x24
    uint8_t  reserved[0xF0];    // +0x44..+0x133
};
static_assert(sizeof(AcmBioMatchedPayload) == 0x134, "AcmBioMatchedPayload must be 0x134 bytes");

struct __attribute__((packed)) AcmBioMatchedCredential {
    uint32_t type;              // +0x00: 3 = kACMCredentialTypeBiometryMatched
    uint32_t version;           // +0x04: 1
    uint32_t reserved0;         // +0x08: 0
    uint32_t reserved1;         // +0x0C: 0xFFFFFFFF
    uint64_t timestamp;         // +0x10: uptime / 0
    uint32_t reserved2;         // +0x18: 0
    uint32_t dataLength;        // +0x1C: sizeof(AcmBioMatchedPayload) = 0x134 (> 0x130)
    AcmBioMatchedPayload data;  // +0x20
};
static_assert(sizeof(AcmBioMatchedCredential) == 0x154, "AcmBioMatchedCredential must be 0x154 bytes");

using FnCreateExtForm  = void *(*)(const void *extForm, size_t extFormLen);
using FnAddCredential  = int32_t (*)(IOService *acm, void *handle, const void *cred, uint32_t scope);
using FnDeleteContext  = int32_t (*)(IOService *acm, void *handle);
using FnEnvSetVariable = int32_t (*)(uint64_t callerMask, uint32_t varId, const void *data, size_t size);

struct Bridge {
    IOService *acm;
    bool       ready;
    FnCreateExtForm  fnCreateExtForm;
    FnAddCredential  fnAddCredential;
    FnDeleteContext  fnDeleteContext;
    FnEnvSetVariable fnEnvSetVariable;

    template <typename Fn>
    static Fn signCodePtr(uintptr_t addr) {
        void *signedPtr = ptrauth_sign_unauthenticated(
            reinterpret_cast<void *>(addr),
            ptrauth_key_function_pointer,
            ptrauth_function_pointer_type_discriminator(Fn));
        Fn fn = nullptr;
        memcpy(&fn, &signedPtr, sizeof(fn));
        return fn;
    }

    bool attach() {
        if (ready) return true;
        OSDictionary *match = IOService::serviceMatching("AppleCredentialManager");
        if (!match) return false;
        IOService *svc = IOService::copyMatchingService(match);
        match->release();
        if (!svc) return false;

        uintptr_t rawVtable = *reinterpret_cast<uintptr_t *>(svc);
        uintptr_t vtable = reinterpret_cast<uintptr_t>(
            ptrauth_strip(reinterpret_cast<void *>(rawVtable), ptrauth_key_asda));

        // Sanity-check the 26C5035r __DATA permission table before enabling bit 59.
        volatile uint64_t *credTable = reinterpret_cast<volatile uint64_t *>(vtable + kDeltaCredTable);
        // Entry 3 (stride 0x30 = 6 u64s): op1(add) is at u64 index 4.
        const uint64_t bioAddMask = credTable[3 * 6 + 4];
        // Entry 18 (BiometryMatchAttempted): op1(add) must equal kKernelCallerBit59.
        const uint64_t attemptAddMask = credTable[18 * 6 + 4];
        // Env slot 6: +0x00 varId == 6, +0x18 setMask == kExpectedSepBioMask.
        volatile uint64_t *envSlot6 = reinterpret_cast<volatile uint64_t *>(vtable + kDeltaEnvSlot6);
        const uint32_t envVarId = static_cast<uint32_t>(envSlot6[0] & 0xFFFFFFFFu);
        const uint64_t envSetMask = envSlot6[3];

        const bool bioMaskOk = (bioAddMask == kExpectedSepBioMask) ||
                               (bioAddMask == (kExpectedSepBioMask | kKernelCallerBit59));
        const bool envMaskOk = (envVarId == 6u) &&
                               ((envSetMask == kExpectedSepBioMask) ||
                                (envSetMask == (kExpectedSepBioMask | kEnvInternalMask)));
        if (!bioMaskOk || attemptAddMask != kKernelCallerBit59 || !envMaskOk) {
            IOLog("[fingerprint] acm-bridge: layout mismatch (bio=0x%llx att=0x%llx env=%u/0x%llx); disabled\n",
                  (unsigned long long)bioAddMask, (unsigned long long)attemptAddMask,
                  envVarId, (unsigned long long)envSetMask);
            svc->release();
            return false;
        }

        // Enable kernel-only bit 59 on kACMCredentialTypeBiometryMatched and internal bit on env var 6.
        credTable[3 * 6 + 4] = kExpectedSepBioMask | kKernelCallerBit59;
        envSlot6[3] = kExpectedSepBioMask | kEnvInternalMask;

        acm = svc; // keep retained reference
        fnCreateExtForm  = signCodePtr<FnCreateExtForm>(vtable + kDeltaCreateExtForm);
        fnAddCredential  = signCodePtr<FnAddCredential>(vtable + kDeltaAddCredential);
        fnDeleteContext  = signCodePtr<FnDeleteContext>(vtable + kDeltaDeleteContext);
        fnEnvSetVariable = signCodePtr<FnEnvSetVariable>(vtable + kDeltaEnvSetVariable);
        ready = true;
        IOLog("[fingerprint] acm-bridge: attached to AppleCredentialManager (26C5035r KE[0])\n");
        return true;
    }

    bool setBiometryAvailable(bool available) {
        if (!ready && !attach()) return false;
        uint8_t val = available ? 1u : 0u; // 1 = Touch ID (Mesa)
        int32_t rc = fnEnvSetVariable(kEnvInternalMask, 6u, &val, sizeof(val));
        IOLog("[fingerprint] acm-bridge: setBiometryType(%u) -> %d\n", (unsigned)val, (int)rc);
        return rc == 0;
    }

    bool grantBiometryMatched(const uint8_t *acmExtForm, size_t acmExtLen,
                              const uint8_t identityUuid[16],
                              const uint8_t catacombUuid[16],
                              const uint8_t dbHash[32]) {
        if (!acmExtForm || !acmExtLen || !identityUuid || !catacombUuid || !dbHash) return false;
        if (!ready && !attach()) return false;

        void *handle = fnCreateExtForm(acmExtForm, acmExtLen);
        if (!handle) {
            IOLog("[fingerprint] acm-bridge: ACMKernContextCreateWithExternalForm failed (len=%zu)\n", acmExtLen);
            return false;
        }

        AcmBioMatchedCredential cred{};
        cred.type = 3u; // kACMCredentialTypeBiometryMatched
        cred.version = 1u;
        cred.reserved1 = 0xFFFFFFFFu;
        cred.dataLength = sizeof(AcmBioMatchedPayload);
        cred.data.flags = 0x04u; // Touch ID (Mesa)
        memcpy(cred.data.identityUuid, identityUuid, 16);
        memcpy(cred.data.catacombUuid, catacombUuid, 16);
        memcpy(cred.data.dbHash, dbHash, 32);

        int32_t rc = fnAddCredential(acm, handle, &cred, 0u);
        (void)fnDeleteContext(acm, handle);
        IOLog("[fingerprint] acm-bridge: ACMSecContextAddCredential(BioMatched) -> %d\n", (int)rc);
        return rc == 0;
    }
};

} // namespace FpAcmBridge
