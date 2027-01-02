#include "Platform.h"
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
IOReturn na_install_model(NaModel *model,uint64_t owner,uint64_t token,NaPlan *packet,
                          size_t size,NaCdsp backend){
    if(!model||!owner||model->packet||!packet||size<sizeof(*packet)||
       size>sizeof(*packet)+NA_LIMIT||packet->count>15||
       na_load(&model->queue,packet,sizeof(*packet),static_cast<uint32_t>(size-sizeof(*packet)),token,backend))
        return kIOReturnBadArgument;
    model->owner=owner;
    model->packet=packet;
    model->size=size;
    for(unsigned i=0;i<packet->count;i++)if(packet->node[i].op==NA_WEIGHT){
        auto md=na_private_buffer(model,i);
        if(!md){
            for(auto *held:model->weights)if(held)held->release();
            bzero(model,sizeof(*model));
            return kIOReturnNoMemory;
        }
        md->release();
    }
    return kIOReturnSuccess;
}
IOMemoryDescriptor *na_private_buffer(NaModel *model,unsigned i){
    if(!model||!model->packet||i>=model->queue.plan.count)return nullptr;
    const auto &n=model->queue.plan.node[i];
    if(n.op==NA_INPUT||n.output)return nullptr;
    if(model->weights[i]){
        model->weights[i]->retain();
        return model->weights[i];
    }
    unsigned span=(na_bytes(&n)+4095u)&~4095u;
    auto md=IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
        kIODirectionInOut,span,4096);
    if(!md)return nullptr;
    void *data=md->getBytesNoCopy();
    if(!data){md->release();return nullptr;}
    bzero(data,span);
    if(n.op==NA_WEIGHT)
        memcpy(data,reinterpret_cast<const uint8_t *>(model->packet+1)+n.offset,na_bytes(&n));
    if(n.op==NA_WEIGHT){
        md->retain();
        model->weights[i]=md;
    }
    return md;
}
IOReturn na_evaluate_model(NaModel *model,uint64_t owner,const void *input,uint32_t len,
                           void *output,uint32_t capacity,uint32_t (*resolve)(void *,uint32_t,int)){
    if(!model||!model->packet||owner!=model->owner)return kIOReturnNotPermitted;
    return na_dispatch13(&model->queue,input,len,output,capacity,resolve)?
        kIOReturnError:kIOReturnSuccess;
}
void na_unload_model(NaModel *model){
    if(!model||!model->packet)return;
    NaDone done;
    while(model->queue.count)na_step(&model->queue,&done,1);
    for(auto *md:model->weights)if(md)md->release();
    IOFreeData(model->packet,model->size);
    bzero(model,sizeof(*model));
}
