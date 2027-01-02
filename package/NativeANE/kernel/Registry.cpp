#include <kern/task.h>
#include "Platform.h"
#include <IOKit/IOLib.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IODeviceTreeSupport.h>

extern "C" IOService *na_publish(IOService *owner, IORegistryEntry *soc, const NaInstaller *api) {
    if (!owner || !soc || !soc->inPlane(gIODTPlane) || !api || !api->remove || !api->install) return nullptr;
    auto s = OSTypeAlloc(IOService);
    if (!s || !s->init()) { if (s) s->release(); return nullptr; }
    s->setName("ane");
    s->setName("ane", gIODTPlane);
    if (!s->setProperty("IOClass", "ANEScheduler") ||
        !s->setProperty("IOProviderClass", "AppleVirtIONeuralEngineDevice") ||
        !s->setProperty("NativeANEABI", NA_VERSION, 32) ||
        !s->setProperty("device_type", "ane") ||
        !s->setProperty("compatible", "qcom,sm8550-cdsp") ||
        !s->setProperty("ane-type", 0x110ULL, 32) ||
        !s->attach(owner)) {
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
