// SPDX-License-Identifier: BSD-2-Clause
// Compile the actual publication and pipe lookup methods on a simulated
// Intel device. Never let an external framebuffer take the panel copy path.
#include "registry.h"
#include <cstddef>
struct IONotifier {};
struct DM { unsigned getFramebufferCount() const { return 0; } };
static void ALOG(const char *, ...) {}
static unsigned gNvHeadsPublished;
static bool gNvAccelArmed;
static constexpr unsigned kNvMaxFB=5;
static std::function<void()> betweenSlots;
static bool OSCompareAndSwapPtr(void *old,void *value,void *volatile *where) {
    if (!__atomic_compare_exchange_n(where,&old,value,false,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST)) return false;
    if (betweenSlots) { auto fn=betweenSlots; betweenSlots=nullptr; fn(); }
    return true;
}
struct Panel : IOService {
    using IOService::IOService;
    bool metaCast(const char *name) const override { return !strcmp(name,"NMIntelFB"); }
};
struct Internal : IOService {
    using IOService::IOService;
    bool metaCast(const char *name) const override { return !strcmp(name,"XeGfxIntelFramebuffer"); }
};
struct Boot : IOService {
    using IOService::IOService;
    const char *getName() const override { return ".Display_boot"; }
};
struct NVAccel {
    IOService *fPCI=nullptr;
    DM *fDM=nullptr;
    IOService *volatile fFBs[kNvMaxFB]={};
    IOService *fFB=nullptr;
    ~NVAccel() {
        for (auto *fb : fFBs) if (fb) fb->release();
        if (fFB) fFB->release();
    }
#include "publisher.inc"
    void publish(IOService &s) { fbPublished(this,nullptr,&s,nullptr); }
};
static unsigned checks, failed;
static void expect(bool ok,const char *name) {
    ++checks;
    if (!ok) { ++failed; std::printf("FAIL %s\n",name); }
}
int main() {
    IOService gpu, foreign, external(2,&gpu), anonymous(5,&gpu);
    Internal panel(1,&gpu), wrong(3,&foreign);
    Boot boot(6,&gpu);
    auto idx="IOFBDependentIndex";
    external.set(idx,new OSNumber(1));
    {
        NVAccel acc;
        acc.fPCI=&gpu;
        acc.publish(external);
        expect(!acc.fFB && !acc.fFBs[4] && !gNvHeadsPublished,"external arrives first");
        acc.publish(panel);
        expect(acc.fFB==&panel && acc.fFBs[4]==&panel,"implicit index owns slot 4");
        struct Pipe { uint8_t pad[0x98]; IOService *fb; } pipe{{},&external};
        unsigned head=0;
        expect(!acc.pipeFramebuffer(&pipe,&head),"external cannot reach panel colour route");
        pipe.fb=&panel;
        expect(acc.pipeFramebuffer(&pipe,&head)==&panel && head==4,"primary pipe retained");
        panel.inactive=true;
        expect(!acc.pipeFramebuffer(&pipe,&head),"retired panel is no longer active");
        panel.inactive=false;
    }
    expect(external.refs==1 && panel.refs==1,"balanced publication refs");
    auto refuses=[&](IOService &s, IOService *pci) {
        NVAccel acc; acc.fPCI=pci; acc.publish(s); return !acc.fFB && !acc.fFBs[4];
    };
    expect(refuses(wrong,&gpu),"foreign GPU");
    expect(refuses(anonymous,&gpu),"missing index alone cannot claim the primary slot");
    expect(!refuses(boot,&gpu),"Apple boot framebuffer can omit the primary index");
    boot.set(idx,new OSNumber(1));
    expect(refuses(boot,&gpu),"an explicit secondary index overrides the boot name");
    expect(refuses(panel,nullptr),"unbound loader");
    for (uint64_t i : {2ull,4ull,0x100000000ull}) {
        external.set(idx,new OSNumber(i));
        expect(refuses(external,&gpu),"secondary, reserved or truncated index refused");
    }
    external.set(idx,new OSObject);
    expect(refuses(external,&gpu),"wrong property type");
    external.set(idx,new OSNumber(0));
    external.duringRead=[&](const char *) { external.inactive=true; };
    expect(refuses(external,&gpu),"retired while acquiring index");
    external.duringRead=nullptr;
    external.inactive=false;
    Panel nm(4,&gpu); nm.set(idx,new OSNumber(4));
    expect(!refuses(nm,&gpu),"NMIntelFB's explicit index 4 remains supported");
    panel.set(idx,new OSNumber(0));
    {
        NVAccel acc; acc.fPCI=&gpu;
        betweenSlots=[&] { acc.publish(external); };
        acc.publish(panel);
        expect(acc.fFB==&panel && acc.fFBs[4]==&panel,"reentrant duplicate cannot split primary and slot");
    }
    expect(panel.refs==1 && external.refs==1 && nm.refs==1,"no leaked services");
    std::printf("Accel panel: %u checks, %u failures\n",checks,failed);
    return failed ? 1 : 0;
}
