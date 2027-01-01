#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the production rejection observer and logger; no VM or device inputs."""
from pathlib import Path
import argparse
import os
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--source', type=Path, default=Path(__file__).resolve().parents[1] / 'package/LegacyDisplayProbe.cpp')
parser.add_argument('--baseline-ref', help='Test original observer behavior from this local Git revision')
args = parser.parse_args()
source = args.source.resolve()
if args.baseline_ref:
    text = subprocess.check_output(['git', '-C', str(source.parents[1]), 'show',
                                    f'{args.baseline_ref}:package/LegacyDisplayProbe.cpp'], text=True)
else:
    text = source.read_text()

# Include complete production definitions, not a model of the observer or logger.
regions = [('volatile uint32_t native_legacy_swap_validation_calls,', 'volatile uint32_t native_legacy_transfer_calls;'),
           ('__attribute__((noinline)) void native_legacy_swap_validation_checkpoint(', '// Last rejected swap request,'),
           ('volatile uint32_t native_legacy_swap_accepted_count,', '// Content statistics of presented frames'),
           ('struct SwapEvent {', 'extern "C" unsigned native_legacy_swap_timeline('),
           ('void native_legacy_swap_validation_observed(', '// Time of the pixel copy')]
production = []
for start, end in regions:
    at = text.index(start)
    production.append(text[at:text.index(end, at)])

harness = r'''
#include <array>
#include <atomic>
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
static uint64_t probeNowUs() {return 1000;}
static bool argPresent;
static uint32_t argValue;
static std::atomic<unsigned> parses;
[[maybe_unused]] static bool PE_parse_boot_argn(const char *name,void *out,int size) {
    assert(std::strcmp(name,"log-display")==0 && size==sizeof(uint32_t));
    ++parses;
    if(argPresent)std::memcpy(out,&argValue,sizeof argValue);
    return argPresent;
}
#define strlcpy hostStrlcpy
static size_t hostStrlcpy(char *out,const char *in,size_t cap) {
    const size_t n=std::strlen(in);
    if(cap){const size_t count=n<cap-1?n:cap-1;std::memcpy(out,in,count);out[count]=0;}
    return n;
}
struct OSMetaClass {
    const char *getClassName() const {return "PrivateSurfaceClassSecret";}
};
struct OSObject {
    mutable std::atomic<unsigned> metaReads{0};
    OSMetaClass meta;
    const OSMetaClass *getMetaClass() const {++metaReads;return &meta;}
};
static std::mutex logMutex;
static std::vector<std::string> messages;
static bool reenter;
[[maybe_unused]] static void IOLog(const char *,...) __attribute__((format(printf,1,2)));
static void IOLog(const char *format,...);
#include "production.inc"
#if EXPORTED_LAYOUT
extern "C" const unsigned native_legacy_request_layout[6]={17,81,1144,1156,1168,3336};
#endif
static void IOLog(const char *format,...) {
    char out[1024];va_list ap;va_start(ap,format);
    const int n=std::vsnprintf(out,sizeof out,format,ap);va_end(ap);
    assert(n>0 && size_t(n)<sizeof out);
    {
        std::lock_guard<std::mutex> lock(logMutex);messages.emplace_back(out);
    }
    // Re-enter the actual observer while its logger is occupied: never wait or recurse.
    if(reenter){reenter=false;native_legacy_swap_validation_observed(false,2,nullptr,nullptr);}
}
static constexpr unsigned layout[6]={17,81,EXPORTED_LAYOUT?1144u:792u,EXPORTED_LAYOUT?1156u:804u,
                                     EXPORTED_LAYOUT?1168u:816u,EXPORTED_LAYOUT?3336u:2624u};
struct Request {
    std::array<unsigned char,3368> bytes{};
    uint32_t state[3]={1,2,3},options[3]={4,5,6},size[2]={3040,2032};
    uint32_t rects[2][4]={{0,0,3040,2032},{1,2,3038,2030}};
    uint64_t surfaces[4]={0xfffffe1234567890ULL,0xfffffe12345678a0ULL,0xfffffe12345678b0ULL,0xfffffe12345678c0ULL};
    void store() {
        std::memcpy(bytes.data()+layout[5],surfaces,sizeof surfaces);
        std::memcpy(bytes.data()+layout[2],state,sizeof state);
        std::memcpy(bytes.data()+layout[3],options,sizeof options);
        std::memcpy(bytes.data()+layout[4],size,sizeof size);
        for(unsigned i=0;i<2;++i)std::memcpy(bytes.data()+layout[i],rects[i],sizeof rects[i]);
    }
    Request() {store();}
};
static void checkSnapshot(const Request &r,unsigned reason) {
    assert(native_legacy_rej_reason==reason);
    for(unsigned i=0;i<4;++i)assert(native_legacy_rej_surfaces[i]==r.surfaces[i]);
    for(unsigned i=0;i<3;++i){assert(native_legacy_rej_state[i]==r.state[i]);assert(native_legacy_rej_options[i]==r.options[i]);}
    for(unsigned i=0;i<2;++i){assert(native_legacy_rej_size[i]==r.size[i]);for(unsigned j=0;j<4;++j)assert(native_legacy_rej_rects[i][j]==r.rects[i][j]);}
    assert(std::strcmp(native_legacy_rej_class,"PrivateSurfaceClassSecret")==0);
}
static void checkSurface(const uint64_t *s) {
    for(unsigned i=0;i<7;++i)assert(native_legacy_rej_surface[i]==s[i]);
}
static void observed(bool accepted,unsigned reason,const void *request,const void *surface) {
    const uint32_t calls=native_legacy_swap_validation_calls,acc=native_legacy_swap_accepted_count,rej=native_legacy_swap_rejected_count;
    const unsigned stages=swapEventCount;
    native_legacy_swap_validation_observed(accepted,reason,request,surface);
    assert(native_legacy_swap_validation_calls==calls+1);
    assert(native_legacy_swap_accepted_count==acc+unsigned(accepted));
    assert(native_legacy_swap_rejected_count==rej+unsigned(!accepted));
    assert(swapEventCount==stages+unsigned(accepted));
    assert(native_legacy_swap_validation_result==unsigned(accepted) && native_legacy_swap_validation_reason==reason);
    assert(native_legacy_swap_request==uintptr_t(request) && native_legacy_swap_surface==uintptr_t(surface));
}
static void count(size_t n) {assert(messages.size()==(EXPECT_LOGS?n:0));}
static void contains(size_t i,const char *part) {if(EXPECT_LOGS)assert(messages.at(i).find(part)!=std::string::npos);}
static void privacy() {
    for(const auto &m:messages) {
        assert(m.starts_with("sheng-fb: swap rejected r=") && m.back()=='\n');
        assert(m.find('\n')==m.size()-1);
        for(const char *secret:{"PrivateSurfaceClassSecret","fffffe123456","0xffff","cls="," s=","ptr=","pixel"})
            assert(m.find(secret)==std::string::npos);
        char pointer[32];std::snprintf(pointer,sizeof pointer,"%llx",(unsigned long long)native_legacy_swap_request);
        if(native_legacy_swap_request)assert(m.find(pointer)==std::string::npos);
        std::snprintf(pointer,sizeof pointer,"%llx",(unsigned long long)native_legacy_swap_surface);
        if(native_legacy_swap_surface)assert(m.find(pointer)==std::string::npos);
    }
}
int main(int argc,char **argv) {
    assert(argc==2);const std::string scenario=argv[1];Request r;OSObject surface;
    const uint64_t detail[7]={3040,2048,0x52476841,0,24320,49807360,49807360};
    native_legacy_surface_rejected(detail[0],detail[1],uint32_t(detail[2]),uint32_t(detail[3]),detail[4],detail[5],detail[6]);
    argPresent=scenario!="default";argValue=scenario=="off"?0:scenario=="two"?2:1;
    if(scenario=="default" || scenario=="off" || scenario=="two") {
        for(unsigned i=0;i<10000;++i)observed(false,1+i%4,r.bytes.data(),&surface);
        assert(messages.empty());checkSnapshot(r,4);checkSurface(detail);assert(surface.metaReads==10000);
    } else if(scenario=="one") {
        for(unsigned i=0;i<10000;++i)observed(false,3,r.bytes.data(),&surface);
        count(1);checkSnapshot(r,3);assert(surface.metaReads==10000);
        // A changed request or pointer with the same reason is deliberately not another line.
        r.size[0]=100;r.options[0]=7;r.surfaces[0]++;r.store();
        observed(false,3,r.bytes.data(),&surface);count(1);checkSnapshot(r,3);
        contains(0,"request_valid=1 st=1/2/3 op=4/5/6 wh=3040x2032 rect0=0,0,3040,2032 rect1=1,2,3038,2030");
        contains(0,"surface_valid=0 surf=0x0 fmt=00000000 planes=0 stride=0 alloc=0 len=0");
    } else if(scenario=="reason") {
        for(unsigned reason:{1u,1u,2u,2u,3u,3u,4u})observed(false,reason,r.bytes.data(),&surface);
        count(4);
        for(size_t i=0;i<4;++i){const auto label="r="+std::to_string(i+1)+" ";contains(i,label.c_str());}
        contains(3,"surface_valid=1 surf=3040x2048 fmt=52476841 planes=0 stride=24320 alloc=49807360 len=49807360");
        for(unsigned i=0;i<10000;++i)observed(false,1+i%4,r.bytes.data(),&surface);
        count(4);checkSurface(detail);
    } else if(scenario=="accepted") {
        // Accepted (including blank reason 5) must neither log, consume budget nor change rejection snapshot.
        for(unsigned i=0;i<10000;++i)observed(true,i%2?5:0,r.bytes.data(),&surface);
        assert(messages.empty() && !parses && !native_legacy_rej_reason && !surface.metaReads);
        assert(swapEventCount==10000 && swapEvents[9999%64].number==10000);
        for(unsigned reason:{1u,2u,3u,4u})observed(false,reason,r.bytes.data(),&surface);
        count(4);checkSnapshot(r,4);checkSurface(detail);
        observed(true,0,nullptr,nullptr);count(4);checkSnapshot(r,4);
    } else if(scenario=="null") {
        observed(false,4,r.bytes.data(),&surface);checkSnapshot(r,4);
        observed(false,1,nullptr,nullptr);checkSnapshot(r,4);checkSurface(detail);count(2);
        contains(1,"r=1 request_valid=0 st=0/0/0 op=0/0/0 wh=0x0 rect0=0,0,0,0 rect1=0,0,0,0 surface_valid=0");
        observed(false,2,r.bytes.data(),nullptr);count(3);assert(!native_legacy_rej_class[0]);checkSurface(detail);
        contains(2,"surface_valid=0 surf=0x0 fmt=00000000 planes=0 stride=0 alloc=0 len=0");
    } else if(scenario=="extremes") {
        for(auto &v:r.state)v=UINT32_MAX;for(auto &v:r.options)v=UINT32_MAX;
        for(auto &v:r.size)v=UINT32_MAX;for(auto &rect:r.rects)for(auto &v:rect)v=UINT32_MAX;r.store();
        native_legacy_surface_rejected(UINT64_MAX,UINT64_MAX,UINT32_MAX,UINT32_MAX,UINT64_MAX,UINT64_MAX,UINT64_MAX);
        observed(false,4,r.bytes.data(),&surface);count(1);checkSnapshot(r,4);
        contains(0,"st=ffffffff/ffffffff/ffffffff op=ffffffff/ffffffff/ffffffff wh=4294967295x4294967295");
        contains(0,"surf=18446744073709551615x18446744073709551615 fmt=ffffffff planes=4294967295 stride=18446744073709551615 alloc=18446744073709551615 len=18446744073709551615");
        if(EXPECT_LOGS)assert(messages[0].size()<640);
    } else if(scenario=="concurrent") {
        observed(false,1,r.bytes.data(),&surface);count(1);
        std::atomic<bool> start{false};std::vector<std::thread> threads;
        for(unsigned t=0;t<8;++t)threads.emplace_back([&,t]{
            while(!start.load(std::memory_order_acquire))std::this_thread::yield();
            for(unsigned i=0;i<10000;++i)native_legacy_swap_validation_observed(false,1+(i+t)%4,nullptr,nullptr);
        });
        start.store(true,std::memory_order_release);for(auto &t:threads)t.join();
        // The old counters/snapshot are not atomic. This checks only the new logger's strict cap.
        if(EXPECT_LOGS)assert(!messages.empty() && messages.size()<=4);else assert(messages.empty());
        for(unsigned i=0;i<100;++i)native_legacy_swap_validation_observed(false,1+i%4,nullptr,nullptr);
        count(4);checkSnapshot(r,1);checkSurface(detail);
    } else if(scenario=="reentrant") {
        reenter=true;native_legacy_swap_validation_observed(false,1,r.bytes.data(),&surface);count(1);
        assert(native_legacy_swap_validation_calls==unsigned(EXPECT_LOGS?2:1));
        assert(native_legacy_swap_rejected_count==unsigned(EXPECT_LOGS?2:1));checkSnapshot(r,1);
        for(unsigned reason:{2u,3u,4u,1u})observed(false,reason,r.bytes.data(),&surface);
        count(4);
    } else std::abort();
    if(EXPECT_LOGS && scenario!="accepted" && scenario!="concurrent")assert(parses==1);
    privacy();
    std::printf("PASS: %s layout=%s lines=%zu\n",argv[1],EXPORTED_LAYOUT?"macos27":"fallback17",messages.size());
}
'''

scenarios = ('default', 'off', 'two', 'one', 'reason', 'accepted', 'null', 'extremes', 'concurrent', 'reentrant')
with tempfile.TemporaryDirectory(prefix='sheng-swap-rejection-') as directory:
    root = Path(directory)
    (root / 'production.inc').write_text('\n'.join(production))
    (root / 'test.cpp').write_text(harness)
    for layout in (0, 1):
        executable = root / f'test-{layout}'
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-pthread',
                        f'-DEXPORTED_LAYOUT={layout}', f'-DEXPECT_LOGS={int(not args.baseline_ref)}',
                        *(['-Wl,-U,_native_legacy_request_layout'] if layout == 0 and os.uname().sysname == 'Darwin' else []),
                        str(root / 'test.cpp'), '-o', str(executable)], check=True)
        for scenario in scenarios:
            subprocess.run([str(executable), scenario], check=True,
                           env={**os.environ, 'ASAN_OPTIONS': 'halt_on_error=1', 'UBSAN_OPTIONS': 'halt_on_error=1'})
print(f'PASS: 20 production-observer scenarios with ASan/UBSan ({args.baseline_ref or "working source"})')
