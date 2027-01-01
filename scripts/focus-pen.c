// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDLib.h>
#include <IOKit/hidsystem/IOHIDLib.h>
#include <sys/sysctl.h>
#include <stdint.h>
#include <stdbool.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <mach/mach_time.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "pen/FocusPenPressure.h"
#include "pen/FocusPenKeymap.h"

static uint32_t buttons;
static IOHIDDeviceRef selected;
static CFMutableSetRef devices;
static volatile sig_atomic_t stopping;
static uint32_t currentPressure;
static uint64_t reportCount, lastReportMs, lastPublishMs;
static int bridgeError,keymapError;
static unsigned keymapOptions;
static bool keymapDirty=true;
static IOHIDEventSystemClientRef eventClient;
static CFMutableDictionaryRef keymapRecords;
static uint64_t nextKeymapMs,lastBridgeMs;
static uint32_t lastBridgePressure;
static IOHIDAccessType inputAccess=kIOHIDAccessTypeUnknown;
static uint64_t nowMs(void) {
    static mach_timebase_info_data_t tb; if(!tb.denom)mach_timebase_info(&tb);
    uint64_t ticks=mach_absolute_time();
    return (ticks/tb.denom*tb.numer+ticks%tb.denom*tb.numer/tb.denom)/1000000;
}
// Anonymous, read-only health data. Never used to authorize pairing or input.
static void publishStatus(bool running, IOReturn inputResult) {
    const char *directory="/private/var/run/unixnu-focus-pen";
    if (geteuid()!=0) return;
    if (mkdir(directory,0755) && errno!=EEXIST) return;
    int dir=open(directory,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    struct stat st;
    if (dir<0) return;
    if (fstat(dir,&st) || !S_ISDIR(st.st_mode) || st.st_uid!=0 || (st.st_mode&022)) {close(dir);return;}
    char temporary[64],body[768];
    snprintf(temporary,sizeof temporary,"status.%ld.tmp",(long)getpid());
    int fd=openat(dir,temporary,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0644);
    if (fd<0) {close(dir);return;}
    const uint64_t now=nowMs();
    inputAccess=IOHIDCheckAccess(kIOHIDRequestTypeListenEvent);
    int n=snprintf(body,sizeof body,
        "{\"version\":1,\"running\":%s,\"sampled_ms\":%llu,\"last_report_ms\":%llu,"
        "\"reports\":%llu,\"pressure\":%u,\"buttons\":%u,\"devices\":%ld,"
        "\"input_result\":%d,\"bridge_error\":%d,\"input_access\":%d,\"keymap_options\":%u,\"keymap_error\":%d}\n",
        running?"true":"false",(unsigned long long)now,(unsigned long long)lastReportMs,
        (unsigned long long)reportCount,currentPressure,buttons,devices?(long)CFSetGetCount(devices):0,
        inputResult,bridgeError,inputAccess,keymapOptions,keymapError);
    bool success=n>0 && (size_t)n<sizeof body && fchmod(fd,0644)==0;
    size_t written=0;
    while (success && written<(size_t)n) {
        ssize_t count=write(fd,body+written,(size_t)n-written);
        if(count<0 && errno==EINTR) continue;
        if(count<=0)success=false;else written+=(size_t)count;
    }
    if(close(fd))success=false;
    if(success)success=renameat(dir,temporary,dir,"status.json")==0;
    if(!success)unlinkat(dir,temporary,0);
    close(dir);lastPublishMs=now;
}
static void stopSignal(int number) { (void)number; stopping = 1; }

static void submit(uint32_t kind, uint32_t value)
{
    uint32_t sample[] = {kind, value};
    static int lastError;
    int error = sysctlbyname("kern.unixnu_pen_input", NULL, NULL, sample, sizeof sample) ? errno : 0;
    bridgeError=error;
    if (error && error != lastError) fprintf(stderr, "unixnu-focus-pen: pressure bridge: %s\n", strerror(error));
    lastError = error;
}

static void restoreKeymaps(void) {
    if(!keymapRecords)return;
    const CFIndex count=CFDictionaryGetCount(keymapRecords);
    const void **records=calloc((size_t)count,sizeof(void *));
    if(records) {
        CFDictionaryGetKeysAndValues(keymapRecords,NULL,records);
        for(CFIndex i=0;i<count;++i) {
            CFDictionaryRef record=records[i];IOHIDServiceClientRef service=(IOHIDServiceClientRef)CFDictionaryGetValue(record,CFSTR("service"));
            CFTypeRef current=IOHIDServiceClientCopyProperty(service,CFSTR("UserKeyMapping"));
            if(current && CFEqual(current,CFDictionaryGetValue(record,CFSTR("applied"))))
                IOHIDServiceClientSetProperty(service,CFSTR("UserKeyMapping"),CFDictionaryGetValue(record,CFSTR("original")));
            if(current)CFRelease(current);
        }
        free(records);
    }
    CFRelease(keymapRecords);keymapRecords=NULL;
}
static void updateKeymaps(uint64_t now) {
    unsigned options=0;size_t size=sizeof options;
    if(sysctlbyname("kern.unixnu_pen_motion",&options,&size,NULL,0) || !pen_motion_valid(options))return;
    if(options!=keymapOptions)keymapDirty=true;
    if(!keymapDirty || buttons || now<nextKeymapMs)return;
    nextKeymapMs=now+1000;
    if(!devices || !CFSetGetCount(devices)) {nextKeymapMs=now+5000;keymapOptions=0;submit(2,0);return;}
    if(!eventClient)eventClient=IOHIDEventSystemClientCreateSimpleClient(NULL);
    if(!keymapRecords)keymapRecords=CFDictionaryCreateMutable(NULL,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
    CFArrayRef services=eventClient?IOHIDEventSystemClientCopyServices(eventClient):NULL;
    unsigned matched=0;bool ok=services && keymapRecords;
    for(CFIndex i=0;ok && i<CFArrayGetCount(services);++i) {
        IOHIDServiceClientRef service=(IOHIDServiceClientRef)CFArrayGetValueAtIndex(services,i);
        if(!penKeyboardService(service))continue;
        ++matched;
        CFTypeRef identifier=IOHIDServiceClientGetRegistryID(service);
        CFDictionaryRef old=identifier?CFDictionaryGetValue(keymapRecords,identifier):NULL;
        CFTypeRef original=old?CFRetain(CFDictionaryGetValue(old,CFSTR("original"))):IOHIDServiceClientCopyProperty(service,CFSTR("UserKeyMapping"));
        if(!original)original=CFArrayCreate(NULL,NULL,0,&kCFTypeArrayCallBacks);
        CFMutableArrayRef map=penKeymap(original,options);
        ok=identifier && map && IOHIDServiceClientSetProperty(service,CFSTR("UserKeyMapping"),map);
        CFTypeRef actual=ok?IOHIDServiceClientCopyProperty(service,CFSTR("UserKeyMapping")):NULL;
        ok=ok && actual && CFEqual(actual,map);
        if(ok) {
            const void *keys[]={CFSTR("service"),CFSTR("original"),CFSTR("applied")};const void *values[]={service,original,map};
            CFDictionaryRef record=CFDictionaryCreate(NULL,keys,values,3,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
            if(record){CFDictionarySetValue(keymapRecords,identifier,record);CFRelease(record);}else ok=false;
        }
        if(actual)CFRelease(actual);if(map)CFRelease(map);if(original)CFRelease(original);
    }
    if(services && keymapRecords) {
        CFIndex count=CFDictionaryGetCount(keymapRecords);
        const void **identifiers=calloc((size_t)count,sizeof(void *));
        if(identifiers) {
            CFDictionaryGetKeysAndValues(keymapRecords,identifiers,NULL);
            for(CFIndex i=0;i<count;++i) {
                bool live=false;
                for(CFIndex j=0;j<CFArrayGetCount(services);++j) {
                    CFTypeRef id=IOHIDServiceClientGetRegistryID((IOHIDServiceClientRef)CFArrayGetValueAtIndex(services,j));
                    if(id && CFEqual(id,identifiers[i])){live=true;break;}
                }
                if(!live)CFDictionaryRemoveValue(keymapRecords,identifiers[i]);
            }
            free(identifiers);
        }
    }
    if(services)CFRelease(services);
    keymapError=ok && matched?0:ENODEV;
    keymapOptions=keymapError?0:options;
    submit(2,keymapOptions);keymapDirty=keymapError!=0;if(keymapDirty)nextKeymapMs=now+5000;
}

static bool focusPen(IOHIDDeviceRef device)
{
    CFTypeRef transport = IOHIDDeviceGetProperty(device, CFSTR(kIOHIDTransportKey));
    return transport && (CFEqual(transport, CFSTR("Bluetooth")) ||
        CFEqual(transport, CFSTR("Bluetooth Low Energy")));
}

static void pressure(void *context, IOReturn status, void *sender,
                     IOHIDReportType type, uint32_t id, uint8_t *report, CFIndex size)
{
    (void)context;
    if (status != kIOReturnSuccess || type != kIOHIDReportTypeInput ||
        size < 0 || !CFSetContainsValue(devices, sender) || !focusPen((IOHIDDeviceRef)sender)) return;
    uint32_t value;
    if (!focus_pen_pressure(id, report, (size_t)size, &value)) return;
    // A composite HID may enumerate keyboard and vendor collections separately.
    // Select only a source that actually emits the pressure report, not the first collection.
    if (!selected) selected = (IOHIDDeviceRef)CFRetain(sender);
    if (sender == selected) {
        currentPressure=value;lastReportMs=nowMs();++reportCount;
        // Keep the 500 ms kernel freshness bound without repeating zero or
        // unchanged steady pressure on every raw packet. Changes stay immediate.
        if(value!=lastBridgePressure || (value && lastReportMs-lastBridgeMs>=100) || bridgeError) {
            submit(0,value);lastBridgePressure=value;lastBridgeMs=lastReportMs;
        }
    }
}

static void button(void *context, IOReturn status, void *sender, IOHIDValueRef input)
{
    (void)context;
    (void)sender;
    if (status != kIOReturnSuccess) return;
    IOHIDElementRef element = IOHIDValueGetElement(input);
    IOHIDDeviceRef device = IOHIDElementGetDevice(element);
    if (!CFSetContainsValue(devices, device) || !focusPen(device) || IOHIDElementGetUsagePage(element) != 7) return;
    const uint32_t usage = IOHIDElementGetUsage(element);
    const uint32_t bit = usage == 0x4e ? 1 : (usage == 0x4b ? 2 : 0);
    if (!bit) return;
    const uint32_t before=buttons;
    if (IOHIDValueGetIntegerValue(input)) buttons |= bit;
    else buttons &= ~bit;
    if(before!=buttons)submit(1,buttons);
}

static void removed(void *context, IOReturn status, void *sender, IOHIDDeviceRef device)
{
    (void)context;
    (void)status;
    (void)sender;
    keymapDirty=true;keymapOptions=0;submit(2,0);
    CFSetRemoveValue(devices, device);
    if (device == selected) { CFRelease(selected); selected = NULL; }
    buttons = 0;
    currentPressure=0;
    submit(1, 0);
    submit(0, 0);
}
static void added(void *context, IOReturn status, void *sender, IOHIDDeviceRef device)
{
    (void)context; (void)sender;
    if (status == kIOReturnSuccess && focusPen(device)) {CFSetAddValue(devices, device);keymapDirty=true;nextKeymapMs=0;}
}

int main(void)
{
    IOHIDManagerRef manager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!manager) return 1;
    devices = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);
    if (!devices) { CFRelease(manager); return 1; }
    int vid = 0x22, pid = 0x4d80;
    const void *keys[] = {CFSTR(kIOHIDVendorIDKey), CFSTR(kIOHIDProductIDKey)};
    CFNumberRef vendor = CFNumberCreate(NULL, kCFNumberIntType, &vid);
    CFNumberRef product = CFNumberCreate(NULL, kCFNumberIntType, &pid);
    if (!vendor || !product) return 1;
    const void *values[] = {vendor, product};
    CFDictionaryRef match = CFDictionaryCreate(NULL, keys, values, 2,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!match) return 1;
    IOHIDManagerSetDeviceMatching(manager, match);
    CFRelease(match);
    CFRelease(vendor);
    CFRelease(product);
    IOHIDManagerRegisterInputReportCallback(manager, pressure, NULL);
    int keyboardPage=7;
    CFNumberRef page=CFNumberCreate(NULL,kCFNumberIntType,&keyboardPage);
    const void *valueKeys[]={CFSTR(kIOHIDElementUsagePageKey)};const void *valueValues[]={page};
    CFDictionaryRef valueMatch=CFDictionaryCreate(NULL,valueKeys,valueValues,1,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
    if(valueMatch) {IOHIDManagerSetInputValueMatching(manager,valueMatch);CFRelease(valueMatch);}if(page)CFRelease(page);
    IOHIDManagerRegisterInputValueCallback(manager, button, NULL);
    IOHIDManagerRegisterDeviceMatchingCallback(manager, added, NULL);
    IOHIDManagerRegisterDeviceRemovalCallback(manager, removed, NULL);
    IOHIDManagerScheduleWithRunLoop(manager, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    IOReturn opened=IOHIDManagerOpen(manager,kIOHIDOptionsTypeNone);
    if(opened!=kIOReturnSuccess) {publishStatus(false,opened);return 1;}
    publishStatus(true,opened);
    signal(SIGINT, stopSignal); signal(SIGTERM, stopSignal);
    const uint64_t started=nowMs();
    while (!stopping) {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode,1.0,false);
        const uint64_t now=nowMs();updateKeymaps(now);
        const uint64_t period=lastReportMs && now-lastReportMs<2000?1000:3000;
        if(now-lastPublishMs>=period) {
            IOHIDAccessType before=inputAccess;publishStatus(true,opened);
            if(before==kIOHIDAccessTypeGranted && inputAccess!=kIOHIDAccessTypeGranted) {
                currentPressure=buttons=0;submit(0,0);submit(1,0);
                IOHIDManagerClose(manager,kIOHIDOptionsTypeNone);publishStatus(true,opened);
            }
            if(inputAccess==kIOHIDAccessTypeGranted && (before!=kIOHIDAccessTypeGranted || opened!=kIOReturnSuccess)) {
                IOHIDManagerClose(manager,kIOHIDOptionsTypeNone);
                opened=IOHIDManagerOpen(manager,kIOHIDOptionsTypeNone);publishStatus(opened==kIOReturnSuccess,opened);
            }
        }
        // TCC can cache a denial for the process lifetime. launchd restarts
        // this denied listener at its existing 30 s throttle, using the user's
        // normal authorization, rather than attempting to change that policy.
        if(inputAccess==kIOHIDAccessTypeDenied && now-started>=30000)break;
    }
    submit(2,0);restoreKeymaps();if(eventClient)CFRelease(eventClient);
    submit(1, 0); submit(0, 0);
    currentPressure=buttons=0;publishStatus(false,opened);
    IOHIDManagerClose(manager, kIOHIDOptionsTypeNone);
    IOHIDManagerUnscheduleFromRunLoop(manager, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    if (selected) CFRelease(selected);
    CFRelease(devices);
    CFRelease(manager);
    return 0;
}
