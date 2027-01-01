/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#import "FingerprintReader.h"
#import <CryptoTokenKit/CryptoTokenKit.h>
#import <IOKit/IOKitLib.h>
#import <Security/Security.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/kern_control.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sys_domain.h>
#include <sys/time.h>
#include <unistd.h>
#include "../../package/ShengFingerprint.h"
#include "FingerprintPolicy.h"
#include "FingerprintWakePolicy.h"

// Board transport SPI, pinned to the installed macOS profile. Authentication
// and token objects use CTK's normal smart-card path. Never change authdb here.
@interface TKSlotParameters : NSObject
- (instancetype)initWithMaxBlockSize:(NSInteger)size;
@property NSInteger maxInputLength;
@property NSInteger maxOutputLength;
@property BOOL securePINVerificationSupported;
@end
@interface TKSmartCardSlotEngine : NSObject
- (instancetype)initWithSlotParameters:(TKSlotParameters *)parameters;
- (BOOL)setupWithName:(NSString *)name delegate:(id)delegate;
- (void)cardPresent:(BOOL)present;
@end
static BOOL cfDictBool(CFDictionaryRef dict, CFStringRef key, BOOL fallback) {
    if (!dict) return fallback;
    CFTypeRef v = CFDictionaryGetValue(dict, key);
    if (!v) return fallback;
    if (CFGetTypeID(v) == CFBooleanGetTypeID()) return CFBooleanGetValue((CFBooleanRef)v) ? YES : NO;
    if (CFGetTypeID(v) == CFNumberGetTypeID()) {
        int n = 0;
        if (CFNumberGetValue((CFNumberRef)v, kCFNumberIntType, &n)) return n != 0;
    }
    return fallback;
}
static BOOL consoleScreenIsLocked(void) {
    io_registry_entry_t root = IORegistryGetRootEntry(kIOMainPortDefault);
    if (root == IO_OBJECT_NULL) return NO;
    CFTypeRef users = IORegistryEntryCreateCFProperty(root, CFSTR("IOConsoleUsers"), kCFAllocatorDefault, 0);
    IOObjectRelease(root);
    if (!users || CFGetTypeID(users) != CFArrayGetTypeID()) {
        if (users) CFRelease(users);
        return NO;
    }
    BOOL locked = NO;
    CFArrayRef arr = (CFArrayRef)users;
    CFIndex count = CFArrayGetCount(arr);
    for (CFIndex i = 0; i < count; ++i) {
        CFTypeRef item = CFArrayGetValueAtIndex(arr, i);
        if (!item || CFGetTypeID(item) != CFDictionaryGetTypeID()) continue;
        CFDictionaryRef d = (CFDictionaryRef)item;
        if (cfDictBool(d, CFSTR("kCGSSessionOnConsoleKey"), NO)) {
            locked = cfDictBool(d, CFSTR("CGSSessionScreenIsLocked"), NO);
            break;
        }
    }
    CFRelease(users);
    return locked;
}
static BOOL servicePowerStateAwake(const char *className, int minAwakeState) {
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(className));
    if (svc == IO_OBJECT_NULL) return YES;
    BOOL awake = YES;
    CFTypeRef pm = IORegistryEntryCreateCFProperty(svc, CFSTR("IOPowerManagement"), kCFAllocatorDefault, 0);
    IOObjectRelease(svc);
    if (pm && CFGetTypeID(pm) == CFDictionaryGetTypeID()) {
        CFTypeRef cur = CFDictionaryGetValue((CFDictionaryRef)pm, CFSTR("CurrentPowerState"));
        if (cur && CFGetTypeID(cur) == CFNumberGetTypeID()) {
            int state = minAwakeState;
            if (CFNumberGetValue((CFNumberRef)cur, kCFNumberIntType, &state)) awake = (state >= minAwakeState);
        }
    }
    if (pm) CFRelease(pm);
    return awake;
}
static BOOL displayIsAwake(void) {
    return servicePowerStateAwake("IODisplayWrangler", 2) && servicePowerStateAwake("IOPMrootDomain", 1);
}
static int openFpControl(void) {
    int fd = socket(PF_SYSTEM, SOCK_DGRAM, SYSPROTO_CONTROL);
    if (fd < 0) return -1;
    struct timeval tv = {.tv_sec = 2, .tv_usec = 0};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct ctl_info info;
    memset(&info, 0, sizeof(info));
    strlcpy(info.ctl_name, SHENG_FP_CTL_NAME, sizeof(info.ctl_name));
    if (ioctl(fd, CTLIOCGINFO, &info) < 0) { close(fd); return -1; }
    struct sockaddr_ctl addr;
    memset(&addr, 0, sizeof(addr));
    addr.sc_len = sizeof(addr);
    addr.sc_family = AF_SYSTEM;
    addr.ss_sysaddr = AF_SYS_CONTROL;
    addr.sc_id = info.ctl_id;
    addr.sc_unit = 0;
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) { close(fd); return -1; }
    return fd;
}
static BOOL getFpStatus(int fd, ShengFpCtlStatus *st) {
    socklen_t len = sizeof(*st);
    memset(st, 0, sizeof(*st));
    return getsockopt(fd, SYSPROTO_CONTROL, SHENG_FP_CTL_GET_STATUS, st, &len) == 0;
}
static BOOL armFpWakeup(int fd) {
    uint8_t req[SHENG_FP_CTL_REQ_HDR_BYTES + SHENG_FP_TA_SENSOR_MIN_SIZE];
    uint8_t rsp[SHENG_FP_CTL_RSP_HDR_BYTES + SHENG_FP_TA_SENSOR_MIN_SIZE];
    sheng_fp_put_le32(req, SHENG_FP_TA_SENSOR_MIN_SIZE);
    sheng_fp_pack_ta_cmd(req + SHENG_FP_CTL_REQ_HDR_BYTES, SHENG_FP_TA_SENSOR_MIN_SIZE,
                         SHENG_FP_TA_TARGET_SENSOR, SHENG_FP_TA_SENSOR_WAKEUP_SETUP, SHENG_FP_TA_SENSOR_MIN_SIZE);
    if (send(fd, req, sizeof(req), 0) != (ssize_t)sizeof(req)) return NO;
    ssize_t n = recv(fd, rsp, sizeof(rsp), 0);
    if (n < (ssize_t)SHENG_FP_CTL_RSP_HDR_BYTES) return NO;
    int32_t taStatus = -1;
    uint32_t payloadLen = 0;
    if (sheng_fp_ctl_parse_rsp_hdr(rsp, (size_t)n, &taStatus, &payloadLen) != 0) return NO;
    return taStatus == 0;
}
static BOOL triggerWakeSubmit(int fd) {
    return setsockopt(fd, SYSPROTO_CONTROL, SHENG_FP_CTL_WAKE_SUBMIT, NULL, 0) == 0;
}
static NSData *readCertificateAt(const char *path) {
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if(fd<0)return nil;
    struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_uid||st.st_mode&077||st.st_nlink!=1||st.st_size<=0||st.st_size>8192){close(fd);return nil;}
    NSMutableData *data=[NSMutableData dataWithLength:(NSUInteger)st.st_size];
    ssize_t n=read(fd,data.mutableBytes,data.length);close(fd);
    if(n!=(ssize_t)data.length)return nil;
    SecCertificateRef cert=SecCertificateCreateWithData(NULL,(__bridge CFDataRef)data);
    if(!cert)return nil;CFRelease(cert);return data;
}
static NSData *readCertificate(void){return readCertificateAt("/var/db/sheng-fp/token/authentication.der");}
static NSData *readAgreementCertificate(void){return readCertificateAt("/var/db/sheng-fp/token/key-management.der");}
static NSData *reply(NSData *data,uint16_t sw){
    NSMutableData *result=data?[data mutableCopy]:[NSMutableData data];
    uint8_t status[]={(uint8_t)(sw>>8),(uint8_t)sw};[result appendBytes:status length:2];return result;
}
static void readerState(BOOL registered,BOOL present,NSString *error){
    NSDictionary *state=@{@"pid":@(getpid()),@"registered":@(registered),@"card_advertised":@(present),@"error":error?:@""};
    NSData *data=[NSJSONSerialization dataWithJSONObject:state options:0 error:nil];
    NSString *path=@"/var/run/sheng-fp-reader.json";
    if([data writeToFile:path options:NSDataWritingAtomic error:nil])
        [[NSFileManager defaultManager] setAttributes:@{NSFilePosixPermissions:@0600} ofItemAtPath:path error:nil];
}
// The public interaction object exposes its request APDU to the slot engine.
@interface TKSmartCardUserInteractionForSecurePINVerification (ShengRequest)
@property(readonly) NSData *APDU;
@end
@interface ShengFingerprintReader : NSObject {
    ShengFpWakePolicyState _wakePolicy;
    int _wakeCtlFd;
    BOOL _wakeArmed;
    uint32_t _wakeBaselineEdges;
    NSTimeInterval _lastLockPoll;
    BOOL _cachedLocked;
    BOOL _cachedAwake;
}
@property TKSmartCardSlotEngine *engine;
@property(copy) NSData *(^signDigest)(NSData *);
@property(copy) BOOL (^verify)(void);
@property(copy) BOOL (^verifyAgreement)(void);
@property(copy) NSData *(^agree)(NSData *);
@property NSData *agreementCertificate;
@property BOOL agreementReceipt;
@property(copy) void (^cancel)(void);
@property NSData *receipt;
@property NSTimeInterval receiptExpires;
@property NSUInteger generation;
@property BOOL verifying;
- (void)cancelVerification;
- (BOOL)identityIsCurrent:(NSData *)certificate;
@property NSData *certificate;
@property dispatch_queue_t presenceQueue;
@property dispatch_source_t timer;
@property dispatch_source_t wakeTimer;
@property BOOL selected;
@property NSData *pendingResponse;
- (void)refresh;
- (void)pollLockscreenTouch;
- (NSData *)responseChunk:(NSUInteger)maximum;
@end
@implementation ShengFingerprintReader
- (instancetype)init {
    self = [super init];
    if (self) {
        _wakeCtlFd = -1;
    }
    return self;
}
- (BOOL)identityIsCurrent:(NSData *)certificate {
    return access("/var/db/sheng-fp/smartcard_disabled",F_OK)!=0&&
           !sheng_fp_wake_is_temp_withdrawn(&_wakePolicy,NSProcessInfo.processInfo.systemUptime)&&
           [certificate isEqual:readCertificate()];
}
- (void)cancelVerification {
    @synchronized(self){self.receipt=nil;self.generation++;}
    if(self.cancel)self.cancel();
}
- (void)refresh {
    NSTimeInterval now=NSProcessInfo.processInfo.systemUptime;
    BOOL expired=NO;
    BOOL locked=consoleScreenIsLocked();
    BOOL tempWithdrawn=NO;
    @synchronized(self){
        if(self.receipt&&now>=self.receiptExpires)expired=YES;
        tempWithdrawn=sheng_fp_wake_refresh_fallback(&_wakePolicy,locked?1:0,now)!=0;
    }
    if(expired)[self cancelVerification];
    // Pairing makes one native token available to login, lock and authorization.
    // macOS selects the authentication policy; no custom login mechanisms.
    BOOL enabled=access("/var/db/sheng-fp/smartcard_disabled",F_OK)!=0&&!tempWithdrawn;
    NSData *cert=enabled?readCertificate():nil;
    NSData *management=cert?readAgreementCertificate():nil;
    BOOL sameManagement=(management==nil&&self.agreementCertificate==nil)||[management isEqual:self.agreementCertificate];
    if(((cert==nil&&self.certificate==nil)||[cert isEqual:self.certificate])&&sameManagement)return;
    [self cancelVerification];
    if(self.certificate)[self.engine cardPresent:NO];
    self.selected=NO;self.pendingResponse=nil;self.certificate=cert;self.agreementCertificate=management;
    if(cert)[self.engine cardPresent:YES];
    readerState(YES,cert!=nil,tempWithdrawn?@"Temporary password fallback after failed touches":nil);
}
- (void)pollLockscreenTouch {
    NSTimeInterval now=NSProcessInfo.processInfo.systemUptime;
    if(now-_lastLockPoll>=0.25||_lastLockPoll==0){
        _cachedLocked=consoleScreenIsLocked();
        _cachedAwake=_cachedLocked?displayIsAwake():NO;
        _lastLockPoll=now;
    }
    BOOL enabled=access("/var/db/sheng-fp/smartcard_disabled",F_OK)!=0;
    BOOL canWatch=NO;
    @synchronized(self){
        canWatch=sheng_fp_wake_should_watch(&_wakePolicy,_cachedLocked?1:0,_cachedAwake?1:0,
            (enabled&&self.certificate!=nil)?1:0,self.verifying?1:0,self.receipt!=nil?1:0,now)!=0;
    }
    if(!canWatch){
        _wakeArmed=NO;
        return;
    }
    if(_wakeCtlFd<0){
        _wakeCtlFd=openFpControl();
        if(_wakeCtlFd<0)return;
    }
    if(!_wakeArmed){
        int opLock=fp_operation_lock();
        if(opLock<0)return;
        ShengFpCtlStatus st0;
        BOOL armed=armFpWakeup(_wakeCtlFd)&&getFpStatus(_wakeCtlFd,&st0);
        close(opLock); // Never hold operation lock while idle-polling.
        if(armed){
            _wakeBaselineEdges=st0.irq_edges;
            _wakeArmed=YES;
        }else{
            close(_wakeCtlFd);
            _wakeCtlFd=-1;
        }
        return;
    }
    ShengFpCtlStatus cur;
    if(!getFpStatus(_wakeCtlFd,&cur)){
        close(_wakeCtlFd);
        _wakeCtlFd=-1;
        _wakeArmed=NO;
        return;
    }
    if(cur.irq_edges==_wakeBaselineEdges)return;
    // Re-verify live lockscreen, display power, and operation lock before tapping Return.
    BOOL lockedNow=consoleScreenIsLocked();
    BOOL awakeNow=lockedNow?displayIsAwake():NO;
    _cachedLocked=lockedNow;_cachedAwake=awakeNow;_lastLockPoll=now;
    int opLock=fp_operation_lock();
    if(opLock<0){
        _wakeArmed=NO;
        return;
    }
    close(opLock);
    BOOL submit=NO;
    @synchronized(self){
        if(sheng_fp_wake_should_watch(&_wakePolicy,lockedNow?1:0,awakeNow?1:0,
            (access("/var/db/sheng-fp/smartcard_disabled",F_OK)!=0&&self.certificate!=nil)?1:0,
            self.verifying?1:0,self.receipt!=nil?1:0,now)){
            sheng_fp_wake_record_submit(&_wakePolicy,now);
            submit=YES;
        }
    }
    _wakeArmed=NO;
    if(submit){
        BOOL ok=triggerWakeSubmit(_wakeCtlFd);
        NSLog(@"Sheng reader lockscreen touch edge %u->%u wake-submit=%d",_wakeBaselineEdges,cur.irq_edges,ok);
    }
}
- (TKSmartCardATR *)engineResetCard:(id)engine {
    (void)engine;[self cancelVerification];self.selected=NO;self.pendingResponse=nil;
    if(!self.certificate)return nil;
    // T=1 ATR, historical bytes identify this board transport. XOR(T0..TCK)=0.
    const uint8_t atr[]={0x3b,0x85,0x01,'S','H','E','N','G',0xd3};
    return [[TKSmartCardATR alloc] initWithBytes:[NSData dataWithBytes:atr length:sizeof(atr)]];
}
- (BOOL)engine:(id)engine setProtocol:(NSUInteger)protocol {(void)engine;return protocol==2;}
- (void)engine:(id)engine powerDownWithEject:(BOOL)eject {(void)engine;(void)eject;[self cancelVerification];self.selected=NO;self.pendingResponse=nil;}
- (NSData *)responseChunk:(NSUInteger)maximum {
    NSData *pending=self.pendingResponse;
    if(!pending)return reply(nil,0x6a86);
    NSUInteger count=MIN(maximum,pending.length);
    NSData *chunk=[pending subdataWithRange:NSMakeRange(0,count)];
    self.pendingResponse=count<pending.length?[pending subdataWithRange:NSMakeRange(count,pending.length-count)]:nil;
    NSUInteger remaining=self.pendingResponse.length;
    return reply(chunk,remaining?(uint16_t)(0x6100|(remaining<256?remaining:0)):0x9000);
}
- (NSData *)engine:(id)engine runUserInteraction:(TKSmartCardUserInteraction *)interaction error:(NSError **)error {
    (void)engine;
    if(![interaction isKindOfClass:[TKSmartCardUserInteractionForSecurePINVerification class]]) {
        if(error)*error=[NSError errorWithDomain:TKErrorDomain code:TKErrorCodeNotImplemented userInfo:nil];return nil;
    }
    TKSmartCardUserInteractionForSecurePINVerification *verification=(id)interaction;
    NSData *command=verification.APDU;
    uint8_t verify[]={0,0x20,0,0x80,8,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff};
    // OpenHanko's independent VERIFY template. A host-supplied PIN cannot use
    // this path: only the slot's secure interaction delegate may call verify.
    BOOL agreement=command.length==sizeof(verify)&&((const uint8_t *)command.bytes)[3]==0x81;
    if(agreement)verify[3]=0x81;
    if(![command isEqual:[NSData dataWithBytes:verify length:sizeof(verify)]]||(agreement&&!self.agreementCertificate)){
        if(error)*error=[NSError errorWithDomain:TKErrorDomain code:TKErrorCodeBadParameter userInfo:nil];return nil;
    }
    NSUInteger generation;NSData *certificate;
    @synchronized(self){
        if(self.verifying||!self.selected||!self.certificate||access("/var/db/sheng-fp/smartcard_disabled",F_OK)==0){
            if(error)*error=[NSError errorWithDomain:TKErrorDomain code:TKErrorCodeCanceledByUser userInfo:nil];return nil;
        }
        [self cancelVerification];self.verifying=YES;
        generation=self.generation;certificate=self.certificate;
    }
    NSLog(@"Sheng reader OpenHanko VERIFY starting hardware operation");
    BOOL success=agreement?(self.verifyAgreement&&self.verifyAgreement()):(self.verify&&self.verify());
    NSData *response=nil;
    BOOL locked=consoleScreenIsLocked();
    BOOL triggeredFallback=NO;
    NSTimeInterval now=NSProcessInfo.processInfo.systemUptime;
    @synchronized(self){
        self.verifying=NO;
        success=success&&generation==self.generation&&self.selected&&
            [self identityIsCurrent:certificate];
        if(success){
            uint8_t receipt[16];arc4random_buf(receipt,sizeof(receipt));
            self.receipt=[NSData dataWithBytes:receipt length:sizeof(receipt)];
            self.receiptExpires=now+8;self.agreementReceipt=agreement;
            response=reply(self.receipt,0x9000);
        }else{[self cancelVerification];response=reply(nil,0x6985);}
        triggeredFallback=sheng_fp_wake_record_verify(&_wakePolicy,success?1:0,locked?1:0,now)!=0;
    }
    NSLog(@"Sheng reader OpenHanko VERIFY completed success=%d",success);
    if(triggeredFallback){
        NSLog(@"Sheng reader reached %u consecutive lockscreen failures; temporarily withdrawing smartcard for %u s",
              SHENG_FP_MAX_LOCK_FAILURES,(unsigned)SHENG_FP_TEMP_WITHDRAW_SEC);
        if(self.presenceQueue)dispatch_async(self.presenceQueue,^{[self refresh];});
    }
    return response;
}
- (NSData *)engine:(id)engine transmit:(NSData *)command {
    (void)engine;
    const uint8_t *b=command.bytes;NSUInteger n=command.length;
    if(n<4||n>1024||b[0]!=0)return reply(nil,0x6e00);
    if(!self.certificate||access("/var/db/sheng-fp/smartcard_disabled",F_OK)==0)return reply(nil,0x6985);
    if(b[1]==0xa4){
        [self cancelVerification];self.pendingResponse=nil;
        const uint8_t aid[]={0xf0,0x53,0x48,0x45,0x4e,0x47,0x01};
        self.selected=n>=12&&b[2]==4&&(b[3]==0||b[3]==0x0c)&&b[4]==sizeof(aid)&&!memcmp(b+5,aid,sizeof(aid))&&(n==12||n==13);
        return reply(nil,self.selected?0x9000:0x6a82);
    }
    if(!self.selected)return reply(nil,0x6985);
    NSUInteger le=256;
    if(n==5)le=b[4]?b[4]:256;
    if(n==7&&b[4]==0) {le=((NSUInteger)b[5]<<8)|b[6];if(!le)le=65536;}
    if(b[1]==0xc0&&b[2]==0&&b[3]==0&&n==5)return [self responseChunk:le];
    self.pendingResponse=nil;
    if(b[1]==0xca&&b[2]==0&&(b[3]==0||b[3]==1)&&(n==4||n==5||(n==7&&b[4]==0))){
        self.pendingResponse=b[3]?self.agreementCertificate:self.certificate;
        if(!self.pendingResponse)return reply(nil,0x6a82);
        return [self responseChunk:le];
    }
    if(b[1]==0x87&&b[2]==0x11&&(b[3]==0x9a||b[3]==0x9d)){
        BOOL agreement=b[3]==0x9d;NSUInteger inputLength=agreement?65:32;
        if(agreement&&!self.agreementCertificate)return reply(nil,0x6a82);
        NSUInteger generation=0;NSData *certificate=nil;NSData *(^signBlock)(NSData *)=nil;BOOL invalidReceipt=NO;
        @synchronized(self){
            // A first SIGN asks CTK for authentication without touching FPC.
            if((n==inputLength+5||n==inputLength+6)&&b[4]==inputLength)return reply(nil,0x6982);
            if((n!=inputLength+21&&n!=inputLength+22)||b[4]!=inputLength+16)return reply(nil,0x6a80);
            NSData *receipt=[NSData dataWithBytes:b+5+inputLength length:16];
            if(!self.receipt||self.agreementReceipt!=agreement||![receipt isEqual:self.receipt]||NSProcessInfo.processInfo.systemUptime>=self.receiptExpires){
                invalidReceipt=YES;
            }else{
                self.receipt=nil; // consume before calling hardware, including failure
                generation=self.generation;certificate=self.certificate;signBlock=agreement?self.agree:self.signDigest;
            }
        }
        if(invalidReceipt){[self cancelVerification];return reply(nil,0x6985);}
        NSData *signature=signBlock?signBlock([NSData dataWithBytes:b+5 length:inputLength]):nil;
        BOOL current=NO;
        @synchronized(self){current=generation==self.generation&&[self identityIsCurrent:certificate];}
        [self cancelVerification];
        if(!current)signature=nil;
        NSLog(@"Sheng reader SIGN finished hardware operation success=%d",signature!=nil);
        return reply(signature,signature?0x9000:0x6985);
    }
    return reply(nil,0x6d00);
}
@end
void sheng_fp_reader_start_with_agreement(BOOL (^verify)(void),NSData *(^signDigest)(NSData *),BOOL (^verifyAgreement)(void),NSData *(^agree)(NSData *),void (^cancel)(void)) {
    static ShengFingerprintReader *reader;
    static dispatch_once_t once;
    dispatch_once(&once,^{
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{
            @autoreleasepool {
                readerState(NO,NO,@"Starting slot transport");
                Class params=NSClassFromString(@"TKSlotParameters"),engine=NSClassFromString(@"TKSmartCardSlotEngine");
                if(![params instancesRespondToSelector:@selector(initWithMaxBlockSize:)]||
                   ![engine instancesRespondToSelector:@selector(initWithSlotParameters:)]||
                   ![engine instancesRespondToSelector:@selector(setupWithName:delegate:)]){
                    readerState(NO,NO,@"No compatible slot transport");NSLog(@"Sheng fingerprint: this macOS has no compatible slot transport");return;
                }
                reader=[ShengFingerprintReader new];reader.signDigest=signDigest;reader.verify=verify;reader.verifyAgreement=verifyAgreement;reader.agree=agree;reader.cancel=cancel;
                TKSlotParameters *p=[[params alloc] initWithMaxBlockSize:8194];p.maxInputLength=1024;p.maxOutputLength=8194;
                if(![p respondsToSelector:@selector(setSecurePINVerificationSupported:)]){
                    readerState(NO,NO,@"No device-side verification capability");reader=nil;return;
                }
                p.securePINVerificationSupported=YES;
                reader.engine=[[engine alloc] initWithSlotParameters:p];
                if(![reader.engine setupWithName:@"Sheng Fingerprint" delegate:reader]){
                    readerState(NO,NO,@"CTK slot registration refused");NSLog(@"Sheng fingerprint: CTK slot registration refused");reader=nil;return;
                }
                readerState(YES,NO,nil);
                dispatch_queue_t queue=dispatch_queue_create("org.unixnu.sheng.fingerprint.presence",DISPATCH_QUEUE_SERIAL);
                reader.presenceQueue=queue;
                reader.timer=dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER,0,0,queue);
                dispatch_source_set_timer(reader.timer,DISPATCH_TIME_NOW,NSEC_PER_SEC,NSEC_PER_SEC/10);
                dispatch_source_set_event_handler(reader.timer,^{[reader refresh];});dispatch_resume(reader.timer);
                dispatch_queue_t wakeQueue=dispatch_queue_create("org.unixnu.sheng.fingerprint.wakewatch",DISPATCH_QUEUE_SERIAL);
                reader.wakeTimer=dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER,0,0,wakeQueue);
                dispatch_source_set_timer(reader.wakeTimer,DISPATCH_TIME_NOW,50*NSEC_PER_MSEC,10*NSEC_PER_MSEC);
                dispatch_source_set_event_handler(reader.wakeTimer,^{[reader pollLockscreenTouch];});dispatch_resume(reader.wakeTimer);
            }
        });
    });
}

void sheng_fp_reader_start(BOOL (^verify)(void),NSData *(^signDigest)(NSData *),void (^cancel)(void)) {
    sheng_fp_reader_start_with_agreement(verify,signDigest,^BOOL{return NO;},^NSData *(NSData *point){(void)point;return nil;},cancel);
}
