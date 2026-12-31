// SPDX-License-Identifier: BSD-2-Clause
// Run the Intel swap worker against the actual IntelFB implementation.
// The OS objects, memory descriptors and completion callbacks are models.
// The production functions are extracted unchanged by test_xifb_sim.sh.
#pragma once
#include "xe_panel_timing.h"
namespace Worker {
using SInt64 = long long;
static SInt64 OSAddAtomic64(int v, SInt64 *p) { const auto n=*p; *p+=v; return n; }
static bool mappingOK=true;
static unsigned mappings;
struct Descriptor { uint64_t length=8294400; uint64_t getLength() { return length; } };
using IOMemoryDescriptor = Descriptor;
static Descriptor desc;
struct IOSurface : OSObject {
    Descriptor *getMemoryDescriptor() { return &desc; }
    unsigned getWidth() { return 1920; }
    unsigned getHeight() { return 1080; }
    unsigned getBytesPerRow() { return 7680; }
    unsigned index = 0;
    unsigned getPixelFormat() { return 0x42475241; }
    unsigned getSurfaceID() { return 1+index; }
};
struct NVRMVramRequest { unsigned version, width, height; };
constexpr unsigned NVRM_VRAM_ABI_VERSION = 2;
struct NVAccel {
    static NVAccel *gAccel;
    unsigned fPanelLines = 1080;
    void *fPCI = nullptr;
    IOReturn askFramebufferForScanout(NVRMVramRequest *q, IOService *service) {
        if (service != ::fb) fault("wrong framebuffer");
        q->width=1920; q->height=1080;
        return kIOReturnSuccess;
    }
};
NVAccel *NVAccel::gAccel;
struct NVDisplayPipe : OSObject {
    const void *iopMapSurface(unsigned, Descriptor *md, uint64_t need) {
        ++mappings;
        if (need != md->getLength()) fault("wrong CPU map length");
        return mappingOK ? md : nullptr;
    }
};
struct Entry { uint64_t off; Descriptor *md; };
static Entry gXeFlipC[2] = {{0x10000000,&desc},{0x14000000,&desc}};
static bool gXeFlipOnPlane, gXePacedFront, gXeHdmiMirror, gXeTimeBreak;
static int gXeFlipFront=-1, gXeFlipPrev=-1, gIopXeFlip=1, gXeFlipTestState;
static int gXeFlipUs, gXeFlipUsMax, gXeSwapUs, gXeSwapUsMax;
static SInt64 gCntXeFlipOk, gCntXeFlipFallback, gCntXeFlipBusy, gCntXeTileFlip;
static SInt64 gCntIopVblHit, gCntIopVblMiss, gCntIopSrcSurf, gCntIopOk, gCntIopOkHead[5];
static SInt64 gCntXeSwap, gCntXeSwapLost, gXeTimeDrops;
static XePanelTime::Ledger gXeTimes = {};
static IOLock *gXeTimeLock, *gXeSwapLock;
static const OSSymbol *gXeWaitPlane60;
static int gXeUseVblank60=1;
static struct {
    NVDisplayPipe *pipe; IOService *fb; IOSurface *s; const unsigned *src;
    unsigned w,h,pitch,head; uint64_t t0; int busy; thread_call_t call; unsigned turn;
} gXeSwap;
static bool ready=true, released=false, gXeLazyMap=true;
static SInt64 gCntXeNoCpuMap, gCntXeLateMap, gCntXeMapFailed;
static unsigned signals, copies, unmaps, polls, turn;
static uint64_t nvXeUs(uint64_t t) { return (sim().ns-t)/1000; }
static int nvXeFlipEntry(IOSurface *s, unsigned, unsigned) { return int(s->index); }
static void nvXeFlipDrop(int) { ++unmaps; }
static void nvXeFlipLog(...) {}
static bool nvXeSwapWaitGpu(IOSurface *) { return ready; }
static bool nvAccelSurfCopyReady(IOSurface *, unsigned) { return true; }
static bool nvXeTileIs(IOSurface *) { return false; }
static void nvXeTileShown(...) {}
static void nvXeHdmiSend(...) { fault("unexpected mirror"); }
static void nvXeFlipTestTry(...) { fault("unexpected flip test"); }
static bool nvXeFlipPause(IOService *, unsigned) { ++polls; return false; }
static bool nvXeWaitVblank(void *, unsigned) { idle(20); return true; }
static bool nvXeSwapCopy() {
    if (!gXeSwap.src) fault("copy attempted without a CPU mapping");
    ++copies;
    return true;
}
static void nvXePanelDone(unsigned n) {
    if (released || n!=turn || !gXeSwap.busy) fault("surface turn out of order");
    released=true;
}
static void _ZN18IOAccelDisplayPipe26signalTransactionInterruptEPv(void *pipe, void *) {
    if (pipe!=gXeSwap.pipe || gXeSwap.busy || !released || !locks().held.empty())
        fault("completion before worker release or under a lock");
    ++signals;
}
#define ALOG(...) ((void)0)
#include "worker.inc"
#undef ALOG

static void exercise() {
    NVAccel accel;
    NVAccel::gAccel=&accel;
    NVDisplayPipe pipe;
    IOSurface surfaces[2];
    surfaces[1].index=1;
    gXeWaitPlane60=OSSymbol::withCStringNoCopy("xgWaitPlane60");
    gXeTimeLock=IOLockAlloc();
    hw().interruptA=true;
    const auto submit = [&](unsigned index, bool shown) {
        auto *s=&surfaces[index];
        const auto ok=gCntXeSwap, lost=gCntXeSwapLost;
        const auto references=fb->refs;
        released=false;
        // With the flip key off, model a request already accepted at
        // dispatch which finds the key turned off at worker execution.
        const auto enabled = gIopXeFlip;
        gIopXeFlip = 1;
        if (!nvXeStartDirect(&pipe,fb,s,4,++turn,1920,1080,7680,&desc)) fault("no direct worker");
        gIopXeFlip = enabled;
        if (!gXeSwap.busy || fb->refs!=references+1 || s->refs!=2 || pipe.refs!=2)
            fault("worker did not pin inputs");
        idle(1);
        if (gXeSwap.busy || !released || signals!=turn || fb->refs!=references || s->refs!=1 || pipe.refs!=1)
            fault("missing or duplicated release/completion");
        if (gCntXeSwap-ok!=shown || gCntXeSwapLost-lost==shown)
            fault("wrong worker outcome");
        if (shown && gIopXeFlip && G(0x701ac)!=gXeFlipC[index].off)
            fault("retired before live");
    };
    step("deferred CPU map refusals");
    const auto reject = [&](unsigned head=4, unsigned w=1920, unsigned h=1080, unsigned pitch=7680) {
        if (nvXeStartDirect(&pipe,fb,&surfaces[0],head,1,w,h,pitch,&desc) || gXeSwap.busy)
            fault("accepted invalid direct worker");
    };
    gXeLazyMap=false; reject(); gXeLazyMap=true;
    gIopXeFlip=0; reject(); gIopXeFlip=1;
    gXeHdmiMirror=true; reject(); gXeHdmiMirror=false;
    gXeFlipTestState=1; reject(); gXeFlipTestState=0;
    accel.fPanelLines=900; reject(); accel.fPanelLines=1080;
    --desc.length; reject(); ++desc.length;
    reject(3); reject(4,1600); reject(4,1920,900); reject(4,1920,1080,7616);
    step("paired swaps and repeat");
    submit(0,true); submit(1,true); submit(1,true);
    if (polls || copies || gXeTimes.live!=3 || gXeTimes.intervals!=2 || gCntXeFlipOk!=3)
        fault("normal direct display repeated the legacy path");
    step("unfinished producer");
    ready=false; submit(0,false); ready=true;
    if (gXeTimes.failed!=1 || G(0x701ac)!=gXeFlipC[1].off) fault("unfinished work was armed");
    step("unconfirmed arm and failed return");
    hw().holdA=true;
    submit(0,false);
    if (gXeTimes.unknown!=1 || gCntXeFlipOk!=3 || gXeFlipFront!=0 || gXeFlipPrev!=1)
        fault("unconfirmed swap retired previous mapping");
    gIopXeFlip=0;
    mappingOK=false;
    submit(0,false);
    if (copies || mappings!=1 || !gXePacedFront) fault("bad mapping changed the plane");
    mappingOK=true;
    submit(0,false);
    if (copies || unmaps || !gXePacedFront) fault("lost a scanout mapping before going home");
    hw().holdA=false; idle(20); submit(0,true);
    if (copies!=1 || unmaps!=8 || gXeTimes.copied!=1 || gXePacedFront) fault("return did not recover");
    if (mappings!=3 || gCntXeNoCpuMap!=3 || gCntXeLateMap!=2 || gCntXeMapFailed!=1)
        fault("wrong deferred mapping counters");
    gIopXeFlip=1;
    step("missing selector uses one legacy wait");
    gXeWaitPlane60->release();
    gXeWaitPlane60=OSSymbol::withCStringNoCopy("missing-selector");
    submit(0,true);
    if (polls!=1 || gXeTimes.live!=4 || gXeTimes.intervals!=2) fault("legacy fallback or broken time span");
    gXeWaitPlane60->release();
    gXeWaitPlane60=OSSymbol::withCStringNoCopy("xgWaitPlane60");
    step("one legacy frame, then re-enable only the wait policy");
    __atomic_store_n(&gXeUseVblank60, 0, __ATOMIC_RELEASE);
    submit(1,true);
    if (polls!=2 || copies!=1) fault("legacy wait was not selected");
    __atomic_store_n(&gXeUseVblank60, 1, __ATOMIC_RELEASE);
    step("600 swaps under changing arrival phase");
    const auto first=hw().frames;
    const auto gaps=gXeTimes.longGap;
    const auto intervals=gXeTimes.intervals;
    const auto direct=gCntXeNoCpuMap;
    for (unsigned i=0; i<600; ++i) {
        idle(1 + (i*7u)%14u);    // up to 14 ms since the preceding release
        submit((i/3u)&1u,true);   // same address on two out of three swaps
    }
    if (hw().frames-first!=600 || gXeTimes.longGap!=gaps || gXeTimes.intervals-intervals!=600 ||
        gCntXeNoCpuMap-direct!=600 || mappings!=3 || copies!=1 || polls!=2)
        fault(str("600 swaps missed budget: %u refreshes, %llu gaps",hw().frames-first,
                  (unsigned long long)(gXeTimes.longGap-gaps)));
    gXeWaitPlane60->release();
    IOLockFree(gXeTimeLock); IOLockFree(gXeSwapLock);
    NVAccel::gAccel=nullptr;
    picture();
}
} // namespace Worker
