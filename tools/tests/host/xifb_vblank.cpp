// SPDX-License-Identifier: BSD-2-Clause
// IntelFB VBL contract. One work-loop reader, control changes on other threads.
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>

using IOReturn = int;
using UInt32 = uint32_t;
using IOSelect = unsigned;
enum { kIOReturnSuccess, kIOReturnUnsupported, kIOReturnNoResources, kIOReturnNotReady,
       kIOReturnBadArgument, kIOFBVBLInterruptType, kIOFBConnectInterruptType };
enum { kEnabledInterruptState = 1, THREAD_UNINT = 0, kMillisecondScale = 1000000 };
#define XIFBLOG(...)
using IOThread = void *;
static IOThread IOThreadSelf() { static thread_local int t; return &t; }
struct IOLock { std::mutex m; std::condition_variable cv; };
static thread_local bool locked;
static std::atomic<bool> sleeping;
static void IOLockLock(IOLock *l) { assert(!locked); l->m.lock(); locked = true; }
static void IOLockUnlock(IOLock *l) { assert(locked); locked = false; l->m.unlock(); }
static void clock_interval_to_deadline(unsigned n, unsigned, uint64_t *dl) { *dl = n; }
static void IOLockSleepDeadline(IOLock *l, void *, uint64_t ms, int) {
    assert(locked);
    sleeping = true;
    std::unique_lock<std::mutex> guard(l->m, std::adopt_lock);
    l->cv.wait_for(guard, std::chrono::milliseconds(ms));
    guard.release();
}
static void IOLockWakeup(IOLock *l, void *, bool) { l->cv.notify_all(); }
struct OSObject {};
using IOFBInterruptProc = void (*)(OSObject *, void *);
struct OSSymbol {
    static const OSSymbol *withCStringNoCopy(const char *) { static OSSymbol sym; return &sym; }
};
struct OSDictionary { void release() {} };
// Use the production interrupt bridge with an in-memory pipe A. Writes to
// the pending register acknowledge the bits, just as the device would.
using u32 = uint32_t;
struct Pipe {
    uint32_t reg[4] = {};
    unsigned acknowledgements = 0;
};
enum { GEN11_DISPLAY_INT_CTL, IIR, IER, IMR, GEN11_DISPLAY_IRQ_ENABLE = 1u << 31, GEN8_PIPE_VBLANK = 1 };
#define GEN8_DE_PIPE_IIR(p) IIR
#define GEN8_DE_PIPE_IER(p) IER
#define GEN8_DE_PIPE_IMR(p) IMR
#define __iomem
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, y) ((x) = (y))
#define smp_load_acquire(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define smp_store_release(p, x) __atomic_store_n(p, x, __ATOMIC_RELEASE)
static u32 raw_reg_read(void *base, unsigned reg) {
    return static_cast<Pipe *>(base)->reg[reg];
}
static void raw_reg_write(void *base, unsigned reg, u32 value) {
    auto *p = static_cast<Pipe *>(base);
    if (reg == IIR) { ++p->acknowledgements; p->reg[IIR] &= ~value; }
    else p->reg[reg] = value;
}
#include "irq.inc"
struct IOService {
    unsigned calls = 0;
    bool armed = false, fail = false, useBridge = false;
    IOReturn callPlatformFunction(const OSSymbol *, bool, void *fn, void *ctx, void *on, void *) {
        assert(locked);
        ++calls;
        if (fail) return kIOReturnNotReady;
        if (useBridge && xg_vblank_set((void (*)(void *))fn, ctx, on != nullptr)) return kIOReturnNotReady;
        armed = on != nullptr;
        return kIOReturnSuccess;
    }
};
struct IONDRVFramebuffer {
    virtual IOReturn registerForInterruptType(IOSelect, IOFBInterruptProc, OSObject *, void *, void **) { return kIOReturnUnsupported; }
    virtual IOReturn unregisterInterrupt(void *) { return kIOReturnUnsupported; }
    virtual IOReturn setInterruptState(void *, UInt32) { return kIOReturnUnsupported; }
};
struct XeGfxIntelFramebuffer : IONDRVFramebuffer {
    IOLock lock;
    IOService gpu;
    bool fMuxOn = false, fTimingOk = true;
    struct { OSObject *target; void *ref; IOFBInterruptProc proc; } fConn{};
    static OSDictionary *serviceMatching(const char *) { return nullptr; }
    static IOService *copyMatchingService(OSDictionary *) { return nullptr; }
    void deskSay() {}
    #include "vbl.inc"
    XeGfxIntelFramebuffer() { fXe = &gpu; fVblLock = &lock; }
    void tick() { vblIrq(this); }
    IOReturn add(IOFBInterruptProc proc, OSObject *target, void *ref, void **id) {
        return registerForInterruptType(kIOFBVBLInterruptType, proc, target, ref, id);
    }
};
static unsigned checks, errors;
static void check(bool cond, const char *why) {
    ++checks;
    if (!cond) { ++errors; fprintf(stderr, "FAIL %s\n", why); }
}
struct Client : OSObject {
    std::atomic<unsigned> calls{0};
    std::atomic<bool> active{true};
};
static void count(OSObject *target, void *ref) {
    auto *client = static_cast<Client *>(target);
    assert(!locked && client && ref == client && client->active);
    ++client->calls;
}
static void bridge() {
    XeGfxIntelFramebuffer fb;
    Pipe pipe;
    Client a, b;
    void *one = nullptr, *two = nullptr;
    fb.gpu.useBridge = true;
    check(fb.add(count, &a, &a, &one) == kIOReturnNotReady, "bridge starts without attached registers");
    xg_vblank_attach(&pipe);
    check(!fb.add(count, &a, &a, &one) && pipe.reg[IER] == 1 && !(pipe.reg[IMR] & 1), "first listener unmasks pipe A");
    pipe.reg[IIR] = GEN8_PIPE_VBLANK;
    unsigned before = pipe.acknowledgements;
    check(!fb.add(count, &b, &b, &two) && !fb.setInterruptState(one, 1) && pipe.acknowledgements == before &&
          pipe.reg[IIR] == GEN8_PIPE_VBLANK, "a pending frame survives control changes");
    xg_vblank_irq(&pipe);
    xg_vblank_irq(&pipe);
    check(a.calls == 1 && b.calls == 1 && !pipe.reg[IIR] && pipe.acknowledgements == before + 1, "two listeners, one VBL, no duplicate");
    check(!fb.setInterruptState(one, 0), "keep only the second listener");
    pipe.reg[IIR] = 4;
    xg_vblank_irq(&pipe);
    check(a.calls == 1 && b.calls == 1, "another pipe event is not a VBL");
    pipe.reg[IMR] = ~0u;
    pipe.reg[IER] = 0;
    xg_vblank_resume();
    check(pipe.reg[IER] == 1 && !(pipe.reg[IMR] & 1), "resume restores the interrupt when requested");
    pipe.reg[IIR] = GEN8_PIPE_VBLANK;
    xg_vblank_irq(&pipe);
    check(a.calls == 1 && b.calls == 2, "resume keeps the same listener");
    check(!fb.unregisterInterrupt(two) && !fb.unregisterInterrupt(one) && pipe.reg[IMR] == ~0u, "last listener masks the pipe");
    before = pipe.acknowledgements;
    xg_vblank_resume();
    check(pipe.acknowledgements == before && pipe.reg[IMR] == ~0u, "disabled source stays masked on resume");
    check(fb.vblTake() && !(pipe.reg[IMR] & 1), "worker alone can borrow a registered source");
    check(!fb.vblTake(), "only one panel waiter");
    before = pipe.acknowledgements;
    check(!fb.add(count, &a, &a, &one) && pipe.acknowledgements == before,
          "adding a client during a loan preserves pending VBL");
    pipe.reg[IIR] = GEN8_PIPE_VBLANK;
    xg_vblank_irq(&pipe);
    check(a.calls == 2 && fb.fVblEdge == 1, "one hardware event serves both readers");
    check(!fb.unregisterInterrupt(one) && !(pipe.reg[IMR] & 1), "client can leave first");
    fb.vblHold(true);
    check(pipe.reg[IMR] == ~0u && fb.fVblEdge == 2 && !fb.vblTake(), "hold cancels pending worker");
    fb.vblGive();
    check(!fb.vblTake(), "blocked pipe stays masked");
    fb.vblHold(false);
    check(fb.vblTake(), "rearmed after hold");
    check(!fb.add(count, &a, &a, &one), "client returns");
    fb.vblGive();
    check(!(pipe.reg[IMR] & 1) && !fb.unregisterInterrupt(one) && pipe.reg[IMR] == ~0u,
          "worker leaving does not turn off the client");
    fb.gpu.fail = true;
    check(!fb.vblTake() && !fb.fVblLoan && !fb.fVblListen, "refused enable never publishes a waiter");
    xg_vblank_attach(nullptr);
}
static void control() {
    XeGfxIntelFramebuffer fb;
    Client c[5];
    void *id[5] = {};
    fb.gpu.fail = true;
    check(fb.add(count, c, c, id) == kIOReturnNotReady && !id[0], "no source before XeGfx is up");
    fb.tick();
    check(!c[0].calls, "failed registration left no handler");
    fb.gpu.fail = false;
    for (unsigned i = 0; i < 4; ++i) check(fb.add(count, &c[i], &c[i], &id[i]) == 0 && id[i], "client gets a slot");
    check(fb.add(count, &c[4], &c[4], &id[4]) == kIOReturnNoResources, "bounded slot count");
    check(fb.gpu.calls == 2 && fb.gpu.armed, "no re-arm when adding listeners to an active pipe");
    unsigned armedAt = fb.gpu.calls;
    fb.tick();
    check(!fb.setInterruptState(id[0], 0) && !fb.setInterruptState(id[1], 1), "independent listener controls");
    fb.tick();
    check(c[0].calls == 1 && c[1].calls == 2 && c[2].calls == 2 && c[3].calls == 2, "one call per enabled listener per VBL");
    check(fb.gpu.calls == armedAt, "listener changes do not acknowledge a pending VBL");
    for (unsigned i = 1; i < 4; ++i) check(!fb.unregisterInterrupt(id[i]), "unregister an active slot");
    check(!fb.gpu.armed && fb.gpu.calls == armedAt + 1, "mask the pipe exactly once at the last listener");
    fb.tick();
    check(c[1].calls == 2 && c[0].calls == 1, "a late interrupt is inert");
    fb.gpu.fail = true;
    check(fb.setInterruptState(id[0], 1) == kIOReturnNotReady, "a failed re-enable is reported");
    fb.tick();
    check(c[0].calls == 1, "failed re-enable leaves the slot disabled");
    fb.gpu.fail = false;
    check(!fb.setInterruptState(id[0], 1) && fb.gpu.armed, "can retry an enable");
    check(!fb.unregisterInterrupt(id[0]) && !fb.gpu.armed, "last handler removed");
    check(fb.setInterruptState(id[0], 1) != 0, "retired registration cannot be enabled");
}
static void retirement() {
    XeGfxIntelFramebuffer fb;
    struct Gate : OSObject { std::atomic<bool> entered{false}, leave{false}, finished{false}; } gate;
    void *id = nullptr;
    auto slow = [](OSObject *o, void *) {
        auto *g = static_cast<Gate *>(o);
        assert(!locked);
        g->entered = true;
        while (!g->leave) std::this_thread::yield();
        g->finished = true;
    };
    check(!fb.add(slow, &gate, nullptr, &id), "install slow client");
    std::thread irq([&] { fb.tick(); });
    while (!gate.entered) std::this_thread::yield();
    std::atomic<bool> returned{false}, drained{false};
    sleeping = false;
    std::thread remover([&] {
        int r = fb.unregisterInterrupt(id);
        drained = (r == 0 && gate.finished);
        returned = true;
    });
    while (!sleeping && !returned) std::this_thread::yield();
    Client other;
    void *fresh = nullptr;
    check(!fb.add(count, &other, &other, &fresh) && fresh != id, "in-flight slot not recycled during unregister");
    gate.leave = true;
    irq.join(); remover.join();
    check(drained, "unregister waits for a foreign callback to finish");
    check(!fb.unregisterInterrupt(fresh), "new client still owned");
    struct Self : OSObject { XeGfxIntelFramebuffer *fb; void *id; unsigned calls; } self{{}, &fb, nullptr, 0};
    auto retire = [](OSObject *o, void *) {
        auto *s = static_cast<Self *>(o);
        assert(!locked);
        ++s->calls;
        assert(!s->fb->unregisterInterrupt(s->id));
    };
    check(!fb.add(retire, &self, nullptr, &self.id), "register self-removing callback");
    fb.tick(); fb.tick();
    check(self.calls == 1 && !fb.gpu.armed, "self-removal completes without waiting for itself");
}
static void stress() {
    XeGfxIntelFramebuffer fb;
    Client c[4];
    std::atomic<bool> run{true};
    void *first = nullptr;
    assert(!fb.add(count, c, c, &first));
    std::thread irq([&] { while (run) { fb.tick(); std::this_thread::yield(); } });
    while (!c[0].calls.load()) std::this_thread::yield();
    assert(!fb.unregisterInterrupt(first));
    for (unsigned i = 0; i < 4096; ++i) {
        Client *who = &c[i % 4];
        who->active = true;
        void *ref = nullptr;
        assert(!fb.add(count, who, who, &ref));
        assert(!fb.setInterruptState(ref, 0) && !fb.setInterruptState(ref, 1));
        assert(!fb.unregisterInterrupt(ref));
        who->active = false;
    }
    run = false;
    irq.join();
    check(!fb.gpu.armed, "4096 registrations against a live interrupt reader drain");
}
int main() {
    bridge();
    control();
    retirement();
    if (!errors) stress();
    printf("VBlank %u checks, %u failures\n", checks, errors);
    return errors != 0;
}
