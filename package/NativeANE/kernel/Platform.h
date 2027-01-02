#pragma once
#include "NativeANE.h"
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
// The installing connection owns one plan. Install takes the data allocation
// only on success. Token lookup also requires the same task and generation.
struct NaInstaller {
    IOReturn (*remove)(IOUserClient *,uint64_t);
    IOReturn (*install)(IOUserClient *,task_t,NaPlan *,size_t,uint64_t *);
};
extern "C" IOService *na_publish(IOService *,IORegistryEntry *,const NaInstaller *);
// One zero-initialized model per slot. The transport lease serializes dispatch.
struct NaModel {
    NaQueue queue;
    IOMemoryDescriptor *weights[NA_MAX];
    NaPlan *packet;
    size_t size;
    uint64_t owner;
};
IOReturn na_install_model(NaModel *,uint64_t,uint64_t,NaPlan *,size_t,NaCdsp);
IOReturn na_evaluate_model(NaModel *,uint64_t,const void *,uint32_t,void *,uint32_t,
                           uint32_t (*)(void *,uint32_t,int));
IOMemoryDescriptor *na_private_buffer(NaModel *,unsigned);
void na_unload_model(NaModel *);

// A trusted kernel loader lends an exclusive v73 method-1 session. It must
// successfully unbind (null session, zero handle) before closing the PD.
struct NaTransport { void *session; uint32_t handle; };
struct NaProvider {
    NaTransport transport;
    // One bit per 4 KiB frame in the 36-bit physical address space.
    static constexpr size_t bitmapBytes = 1U << (36 - 12 - 3);
    uint8_t *seen;
    void *owner;
    IOMemoryDescriptor *(*acquire)(void *,unsigned,unsigned,const NaNode *,uint64_t *);
};
NaCdsp naBackend(NaProvider *);
bool naTransportReady(NaTransport);
bool naTransportBound();
IOReturn naSetTransport(NaTransport);
