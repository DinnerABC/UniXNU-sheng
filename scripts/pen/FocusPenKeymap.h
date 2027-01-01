// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef FOCUS_PEN_KEYMAP_H
#define FOCUS_PEN_KEYMAP_H
#include <IOKit/hidsystem/IOHIDEventSystemClient.h>
#include <IOKit/hidsystem/IOHIDServiceClient.h>
#include "../../drivers/ShengHidInput/PenMotionSettings.h"
// TN2450: set mappings on the exact keyboard service, never the global client.
static const uint64_t penPageKeys[2]={0x70000004eull,0x70000004bull};
static uint64_t penCFNumber(CFTypeRef value) {
    int64_t number=0;
    if(value && CFGetTypeID(value)==CFNumberGetTypeID())CFNumberGetValue(value,kCFNumberSInt64Type,&number);
    return (uint64_t)number;
}
static CFMutableArrayRef penKeymap(CFArrayRef original,unsigned options) {
    CFMutableArrayRef map=CFArrayCreateMutable(NULL,0,&kCFTypeArrayCallBacks);
    if(!map)return NULL;
    if(original && CFGetTypeID(original)==CFArrayGetTypeID()) {
        for(CFIndex i=0;i<CFArrayGetCount(original);++i) {
            CFTypeRef entry=CFArrayGetValueAtIndex(original,i);
            if(CFGetTypeID(entry)!=CFDictionaryGetTypeID())continue;
            const uint64_t source=penCFNumber(CFDictionaryGetValue(entry,CFSTR("HIDKeyboardModifierMappingSrc")));
            if(source!=penPageKeys[0] && source!=penPageKeys[1])CFArrayAppendValue(map,entry);
        }
    }
    for(unsigned key=0;key<2;++key) {
        if(pen_motion_key_mode(options,key)==1)continue;
        const int64_t src=(int64_t)penPageKeys[key],dst=0x700000000ll;
        CFNumberRef source=CFNumberCreate(NULL,kCFNumberSInt64Type,&src),destination=CFNumberCreate(NULL,kCFNumberSInt64Type,&dst);
        if(!source || !destination){if(source)CFRelease(source);if(destination)CFRelease(destination);CFRelease(map);return NULL;}
        const void *keys[]={CFSTR("HIDKeyboardModifierMappingSrc"),CFSTR("HIDKeyboardModifierMappingDst")};
        const void *values[]={source,destination};
        CFDictionaryRef entry=CFDictionaryCreate(NULL,keys,values,2,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
        CFRelease(source);CFRelease(destination);
        if(!entry){CFRelease(map);return NULL;}CFArrayAppendValue(map,entry);CFRelease(entry);
    }
    return map;
}
static bool penKeyboardService(IOHIDServiceClientRef service) {
    CFTypeRef vid=IOHIDServiceClientCopyProperty(service,CFSTR("VendorID"));
    CFTypeRef pid=IOHIDServiceClientCopyProperty(service,CFSTR("ProductID"));
    CFTypeRef transport=IOHIDServiceClientCopyProperty(service,CFSTR("Transport"));
    const bool match=penCFNumber(vid)==0x22 && penCFNumber(pid)==0x4d80 && transport &&
        (CFEqual(transport,CFSTR("Bluetooth")) || CFEqual(transport,CFSTR("Bluetooth Low Energy"))) &&
        IOHIDServiceClientConformsTo(service,1,6);
    if(vid)CFRelease(vid);if(pid)CFRelease(pid);if(transport)CFRelease(transport);
    return match;
}
#endif
