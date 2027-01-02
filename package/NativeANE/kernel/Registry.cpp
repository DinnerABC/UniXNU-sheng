#include <kern/task.h>
#include "Platform.h"
#include <IOKit/IOLib.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSMetaClass.h>

extern "C" IOService *na_publish(IOService *owner, IORegistryEntry *soc, const NaInstaller *api) {
    if (!owner || !soc || !soc->inPlane(gIODTPlane) || !api || !api->remove || !api->install) return nullptr;
    // Prefer built-in AppleARMIODevice (zero extra vtable/MetaClass footprint in
    // XNU prelink) so both IODeviceTree/ane and IOServiceMatching("AppleARMIODevice")
    // match natively; fall back to base IOService if unavailable.
    OSObject *obj = OSMetaClass::allocClassWithName("AppleARMIODevice");
    IOService *s = OSDynamicCast(IOService, obj);
    if (!s) {
        if (obj) obj->release();
        s = OSTypeAlloc(IOService);
    }
    if (!s || !s->init()) { if (s) s->release(); return nullptr; }
    s->setName("ane");
    s->setName("ane", gIODTPlane);

    // Apple IODeviceTree properties MUST be OSData (raw bytes); MobileGestalt /
    // VisionCore calls -[NSData bytes] directly on ane-type and crashes on OSNumber.
    static const uint32_t kAneType = 0x00000110U;
    static const char kDevType[] = "ane";
    static const char kCompat[] = "qcom,sm8550-cdsp";
    OSData *aneTypeData = OSData::withBytes(&kAneType, sizeof(kAneType));
    OSData *devTypeData = OSData::withBytes(kDevType, sizeof(kDevType));
    OSData *compatData  = OSData::withBytes(kCompat, sizeof(kCompat));
    bool ok = aneTypeData && devTypeData && compatData &&
              s->setProperty("ane-type", aneTypeData) &&
              s->setProperty("device_type", devTypeData) &&
              s->setProperty("compatible", compatData) &&
              s->setProperty("IOProviderClass", "AppleVirtIONeuralEngineDevice") &&
              s->setProperty("NativeANEABI", NA_VERSION, 32) &&
              s->attach(owner);
    if (aneTypeData) aneTypeData->release();
    if (devTypeData) devTypeData->release();
    if (compatData) compatData->release();
    if (!ok) {
        s->release();
        return nullptr;
    }
    if (!s->start(owner)) {
        s->detach(owner);
        s->release();
        return nullptr;
    }
    if (!s->attachToParent(soc, gIODTPlane)) {
        s->stop(owner);
        s->detach(owner);
        s->release();
        return nullptr;
    }
    s->registerService();
    return s;
}
