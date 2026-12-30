/*
 * NullMoth NVIDIA driver for macOS
 * Copyright (c) 2026 NullMoth Systems.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */

#include "nvrm_off.h"
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <sys/sysctl.h>
#include <kern/thread_call.h>
#include <kern/clock.h>          // clock_get_uptime/nanoseconds_to_absolutetime: the 0x980 rescan throttle
#include <libkern/OSAtomic.h>
#define FBLOG(fmt, ...) IOLog("NVRM-agdc: " fmt "\n", ##__VA_ARGS__)
#include <mach/kmod.h>
extern "C" kern_return_t _start(kmod_info_t *ki, void *d); extern "C" kern_return_t _stop(kmod_info_t *ki, void *d);
#ifdef NMX_XEGFX
// the same AGDC for the Intel GPU over XeGfx (branch xe): IOPresentment pairs a framebuffer with its display pipe only
// through an AGDC service on the GPU, so without one WindowServer finds no pipe for the boot framebuffer (N-249).
// Own class, bundle and sysctl names, because NVRMAGDC loads on the same machine.
extern "C" { KMOD_EXPLICIT_DECL(org.watchthelight.XeGfxAGDC, "0.1.1", _start, _stop) }
#define NVDADeviceControl XeGfxDeviceControl
#define NVDAGDCLoader     XeGfxAGDCLoader
// the panel's own class: with a second GPU another IONDRVFramebuffer exists, and taking the first match found the wrong one
#define AGDC_FB_CLASS     "XeGfxIntelFramebuffer"
#define AGDC_VENDOR       "Intel"
#define AGDC_VENDOR_ID    0x8086
#define nvrmfb_agdc xegfx_agdc
#define sysctl__debug_nvrmfb_agdc sysctl__debug_xegfx_agdc
#define nvrmfb_agdc_cmds xegfx_agdc_cmds
#define sysctl__debug_nvrmfb_agdc_cmds sysctl__debug_xegfx_agdc_cmds
#define nvrmfb_agdc_refused xegfx_agdc_refused
#define sysctl__debug_nvrmfb_agdc_refused sysctl__debug_xegfx_agdc_refused
#define nvrmfb_agdc_last_refused xegfx_agdc_last_refused
#define sysctl__debug_nvrmfb_agdc_last_refused sysctl__debug_xegfx_agdc_last_refused
#define nvrmfb_agdc_k5 xegfx_agdc_k5
#define sysctl__debug_nvrmfb_agdc_k5 sysctl__debug_xegfx_agdc_k5
#define nvrmfb_agdc_k5_link xegfx_agdc_k5_link
#define sysctl__debug_nvrmfb_agdc_k5_link sysctl__debug_xegfx_agdc_k5_link
#define nvrmfb_agdc_k5_caps xegfx_agdc_k5_caps
#define sysctl__debug_nvrmfb_agdc_k5_caps sysctl__debug_xegfx_agdc_k5_caps
#define nvrmfb_agdc_k5_why xegfx_agdc_k5_why
#define sysctl__debug_nvrmfb_agdc_k5_why sysctl__debug_xegfx_agdc_k5_why
#define nvrmfb_agdc_fbmap xegfx_agdc_fbmap
#define sysctl__debug_nvrmfb_agdc_fbmap sysctl__debug_xegfx_agdc_fbmap
#define nvrmfb_agdc_rescans xegfx_agdc_rescans
#define sysctl__debug_nvrmfb_agdc_rescans sysctl__debug_xegfx_agdc_rescans
#define nvrmfb_agdc_maxfb xegfx_agdc_maxfb
#define sysctl__debug_nvrmfb_agdc_maxfb sysctl__debug_xegfx_agdc_maxfb
#define nvrmfb_agdc_k5_asked xegfx_agdc_k5_asked
#define sysctl__debug_nvrmfb_agdc_k5_asked sysctl__debug_xegfx_agdc_k5_asked
#define nvrmfb_agdc_k5_link_mask xegfx_agdc_k5_link_mask
#define sysctl__debug_nvrmfb_agdc_k5_link_mask sysctl__debug_xegfx_agdc_k5_link_mask
#define nvrmfb_agdc_k5_caps_mask xegfx_agdc_k5_caps_mask
#define sysctl__debug_nvrmfb_agdc_k5_caps_mask sysctl__debug_xegfx_agdc_k5_caps_mask
#define nvrmfb_agdc_k5_last_refused_idx xegfx_agdc_k5_last_refused_idx
#define sysctl__debug_nvrmfb_agdc_k5_last_refused_idx sysctl__debug_xegfx_agdc_k5_last_refused_idx
#define nvrmfb_agdc_client_ack xegfx_agdc_client_ack
#define sysctl__debug_nvrmfb_agdc_client_ack sysctl__debug_xegfx_agdc_client_ack
#define nvrmfb_agdc_client_set xegfx_agdc_client_set
#define sysctl__debug_nvrmfb_agdc_client_set sysctl__debug_xegfx_agdc_client_set
#define nvrmfb_agdc_fbcapex xegfx_agdc_fbcapex
#define sysctl__debug_nvrmfb_agdc_fbcapex sysctl__debug_xegfx_agdc_fbcapex
#define nvrmfb_agdc_fbcapex_asked xegfx_agdc_fbcapex_asked
#define sysctl__debug_nvrmfb_agdc_fbcapex_asked sysctl__debug_xegfx_agdc_fbcapex_asked
#define nvrmfb_agdc_fbcapex_served xegfx_agdc_fbcapex_served
#define sysctl__debug_nvrmfb_agdc_fbcapex_served sysctl__debug_xegfx_agdc_fbcapex_served
#else
extern "C" { KMOD_EXPLICIT_DECL(com.nullmoth.NVRMAGDC, "0.1", _start, _stop) }
#define AGDC_FB_CLASS     "NVRMNVDAFramebuffer"
#define AGDC_VENDOR       "NVIDIA"
#define AGDC_VENDOR_ID    0x10de
#endif
static IOLock *gAgdcLock;
extern "C" kern_return_t _start(kmod_info_t *ki, void *d) {
    gAgdcLock = IOLockAlloc();
    return gAgdcLock ? KERN_SUCCESS : KERN_FAILURE;
}
extern "C" kern_return_t _stop(kmod_info_t *ki, void *d) {
    if (gAgdcLock) IOLockFree(gAgdcLock);
    gAgdcLock = nullptr;
    return KERN_SUCCESS;
}
#include "AppleGraphicsDeviceControl_re.h"
#include "nvrm-agdc-k5.h"
#pragma pack(push, 1)
struct NVAGDCVendorInfo {
    uint32_t version;
    char     vendor[0x20];
    uint32_t vendorID;
    uint32_t vendorClass;
};
struct NVAGDCGPUCapability {
    uint64_t portMask;
    uint64_t portFeatureA;
    uint64_t portFeatureB;
    uint64_t portFeatureC;
    uint32_t countA, countB, countC, countD;
    uint32_t maxFramebuffers;
    IOService *pciDevice;
    IOService *framebuffer[20];
};
#pragma pack(pop)
static_assert(sizeof(NVAGDCVendorInfo) == 0x2c, "AGDCVendorInfo_t is 0x2c");
static_assert(sizeof(NVAGDCGPUCapability) == 0xdc, "AGDCGPUCapability_t is 0xdc");

static int    gAgdcK5 = 0;
static SInt64 gAgdcK5Link = 0, gAgdcK5Caps = 0;
static int    gAgdcK5Why = 0;
static SInt64 gAgdcCmds = 0, gAgdcUnsupported = 0;
static int    gAgdcLastRefused = 0;
static int    gAgdcLogged = 0;
// WindowServer's 4-byte "client set" (0x2001). thanhnndev's AGDC trace (nvidia-macos-driver e196ab19) saw CoreDisplay
// submit display-pipe transactions only once it was accepted; Intel-only until an NVIDIA boot shows the same.
#ifdef NMX_XEGFX
static int    gAgdcClientAck = 1;
#else
static int    gAgdcClientAck = 0;
#endif
static SInt64 gAgdcClientSet = 0;
#ifdef NMX_XEGFX
// <wtl> Colour stages announced below, as a mask: 1 matrix, 2 gamma, 4 linearization (xegfxagdc_fbcapex=0 for none, or
// debug.xegfx_agdc_fbcapex before WindowServer starts); -1, what the framebuffer offers; 0, the replies are the plane-scaler one alone. The masks show which types WindowServer asked for (bit t = type t) and which we served. </wtl>
static int    gAgdcFbcapex = -1;   // <wtl> -1: what the framebuffer says its pipe can do (XeFBPipeColour) </wtl>
static int    gAgdcFbcapexAsked = 0, gAgdcFbcapexServed = 0;
static int    gAgdcScaled = 1;     // <wtl> 1 (xegfxagdc_scaled=0 turns it off): in a scaled mode the plane-scaler answer gives the picture's size (XeFBSource), not the panel's </wtl>
#endif
// Slot-table rescans done while answering 0x980.
static SInt64 gAgdcRescans = 0;

enum { kAgdcMaxFB = 4 };
enum { kAgdcFBMapBytes = 192 };
static_assert(kAgdcMaxFB >= 1 && kAgdcMaxFB <= 8, "IOPresentment's map holds 8");
static char   gAgdcFBMap[kAgdcFBMapBytes] = "never scanned";
static int    gAgdcMaxFBOut = 0;
static int    gAgdcK5Asked = 0, gAgdcK5LinkMask = 0, gAgdcK5CapsMask = 0;
static int    gAgdcK5LastRefusedIdx = -1;

#include "nvrm-agdc-outputs.h"

class NVDADeviceControl : public AppleGraphicsDeviceControl {
    OSDeclareDefaultStructors(NVDADeviceControl)
public:
    AgdcOutputs outputs;
    using AppleGraphicsDeviceControl::vendor_doDeviceAttribute;
    virtual IOReturn vendor_doDeviceAttribute(unsigned int cmd, unsigned long *in, unsigned long inSize,
                                              unsigned long *out, unsigned long *outSize, IOExternalMethodArguments *args) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(NVDADeviceControl, AppleGraphicsDeviceControl)

static IOReturn nvdaK5Answer(const AgdcOutputs &outputs, const AgdcHeads &view, unsigned int cmd,
                              unsigned long *in, unsigned long inSize, unsigned long *out, unsigned long *outSize)
{
    uint32_t t[NVK5_TIMING_WORDS] = {};
    struct nvk5_head h[kAgdcMaxFB] = {};
    // Both wire records begin with the framebuffer index. Let nvk5_answer_heads
    // diagnose invalid records. Do not read other outputs for a single query.
    uint32_t i = kAgdcMaxFB;
    if (in && inSize >= sizeof i) memcpy(&i, in, sizeof i);
    if (i < view.count && view.live(outputs.pci, i)) {
        IOService *fb = view.fb[i];
        unsigned long tBytes = 0; bool have = false;
        OSObject *o = fb->copyProperty("NVRMTiming"); OSData *d = OSDynamicCast(OSData, o);
        if (d) { have = true; tBytes = d->getLength(); if (tBytes == sizeof t) memcpy(t, d->getBytesNoCopy(), sizeof t); }
        OSSafeReleaseNULL(o);
        h[i].t = have ? t : nullptr; h[i].tBytes = tBytes;
#ifdef NMX_XEGFX
        if (gAgdcScaled && have) {
            OSObject *so = fb->copyProperty("XeFBSource"); OSData *sd = OSDynamicCast(OSData, so); uint32_t z[2] = {};
            if (sd && sd->getLength() == sizeof z) memcpy(z, sd->getBytesNoCopy(), sizeof z);
            OSSafeReleaseNULL(so);
            if (z[0] && z[1] && z[0] <= 16384 && z[1] <= 16384) { h[i].sw = z[0]; h[i].sh = z[1]; }
        }
#endif
        if (!outputs.current(view, i)) h[i].t = nullptr;
    }
    int why = 0; int32_t idx = -1;
    int r = nvk5_answer_heads(cmd, in, inSize, out, outSize ? *outSize : 0, h, view.count, &why, &idx);
    const UInt32 bit = (idx >= 0 && idx < 32) ? (1u << idx) : 0;
    if (bit) OSBitOrAtomic(bit, (volatile UInt32 *)&gAgdcK5Asked);
    if (r == NVK5_R_LINK) { OSAddAtomic64(1, &gAgdcK5Link); OSBitOrAtomic(bit, (volatile UInt32 *)&gAgdcK5LinkMask); return kIOReturnSuccess; }
    if (r == NVK5_R_CAPS) { OSAddAtomic64(1, &gAgdcK5Caps); OSBitOrAtomic(bit, (volatile UInt32 *)&gAgdcK5CapsMask); return kIOReturnSuccess; }
    if (r == NVK5_R_UNSUPPORTED) return kIOReturnUnsupported;
    __atomic_store_n(&gAgdcK5Why, why, __ATOMIC_RELAXED);
    __atomic_store_n(&gAgdcK5LastRefusedIdx, idx, __ATOMIC_RELAXED);
    int logged = OSIncrementAtomic(&gAgdcLogged);
    if (logged < 40) FBLOG("AGDC K5: command %#x index %d NOT answered (why %#x, %u slot(s)) [%d/40]", cmd, idx, why, view.count, logged + 1);
    return r == NVK5_R_BADARG ? kIOReturnBadArgument : kIOReturnNotFound;
}

#ifdef NMX_XEGFX
// 0x711 types 1, 2 and 4 use the same index as the plane scaler. The
// boot switch can override the primary as before, but cannot manufacture
// a colour stage that a secondary framebuffer did not publish.
static unsigned xegfxColourStages(const AgdcOutputs &outputs, const AgdcHeads &view, unsigned idx)
{
    const int mask = gAgdcFbcapex;
    if (!mask || !view.live(outputs.pci, idx)) return 0;
    unsigned value = 0;
    if (idx == 0 && mask > 0) value = (unsigned)mask & 7;
    else {
        OSObject *o = view.fb[idx]->copyProperty("XeFBPipeColour");
        if (OSNumber *n = OSDynamicCast(OSNumber, o)) value = n->unsigned32BitValue() & 7;
        OSSafeReleaseNULL(o);
        if (mask >= 0) value &= (unsigned)mask;
    }
    return outputs.current(view, idx) ? value : 0;
}
static bool xegfxFbcapexAnswer(const AgdcOutputs &outputs, const AgdcHeads &view,
                                unsigned long *in, unsigned long inSize, unsigned long *out, unsigned long *outSize)
{
    if (!in || !out || !outSize || inSize != sizeof(NVAGDCFBExtCap) || *outSize != sizeof(NVAGDCFBExtCap)) return false;
    const uint32_t idx = ((const NVAGDCFBExtCap *)in)->fbIndex, type = ((const NVAGDCFBExtCap *)in)->type;
    if (type < 32) OSBitOrAtomic(1u << type, (volatile UInt32 *)&gAgdcFbcapexAsked);
    if (!gAgdcK5 || (type != 1 && type != 2 && type != 4) || !(xegfxColourStages(outputs, view, idx) & type)) return false;
    NVAGDCFBExtCap *c = (NVAGDCFBExtCap *)out; nvk5_zero(c, sizeof *c);   // in may be out: idx and type are read already
    c->fbIndex = idx; c->type = type; c->count = 1;
    uint8_t *e = c->entry[0];
    if (type == 1) {
        nvk5_put32(e, 0x000, 5); nvk5_put32(e, 0x010, 8); nvk5_put32(e, 0x020, 0x30700);
        nvk5_put32(e, 0x024, 0xbf800000); nvk5_put32(e, 0x028, 0x3f800000);   // floats -1.0 and 1.0
    } else {
        const bool g = type == 2;
        nvk5_put32(e, 0x000, g ? 0x101001 : 0x100001); nvk5_put32(e, 0x004, g ? 3 : 2);
        nvk5_put32(e, 0x00c, g ? 0x41855555 : 0x41055555);   // applied within 16.67 or 8.33 ms
        nvk5_put32(e, 0x010, g ? 0x10 : 8);
        nvk5_put32(e, 0x024, 0x3f800000); nvk5_put32(e, 0x028, 1024);         // 0 to 1.0, 1024 entries
    }
    OSBitOrAtomic(1u << type, (volatile UInt32 *)&gAgdcFbcapexServed);
    return true;
}
#endif

IOReturn NVDADeviceControl::vendor_doDeviceAttribute(unsigned int cmd, unsigned long *in, unsigned long inSize,
                                                     unsigned long *out, unsigned long *outSize, IOExternalMethodArguments *args)
{
    OSAddAtomic64(1, &gAgdcCmds);
    if (cmd == 1) {
        if (!out || !outSize || *outSize != sizeof(NVAGDCVendorInfo)) return kIOReturnBadArgument;
        NVAGDCVendorInfo *v = (NVAGDCVendorInfo *)out; bzero(v, sizeof *v);
        v->version = 0x30000; strlcpy(v->vendor, AGDC_VENDOR, sizeof v->vendor); v->vendorID = AGDC_VENDOR_ID; v->vendorClass = 2;
        return kIOReturnSuccess;
    }
    if (cmd == 0x980) {
        if (!out || !outSize || *outSize != sizeof(NVAGDCGPUCapability)) return kIOReturnBadArgument;
        outputs.refresh(false);
        AgdcHeads view;
        outputs.snapshot(view);
        NVAGDCGPUCapability *c = (NVAGDCGPUCapability *)out; bzero(c, sizeof *c);
        return outputs.capability(view, c) ? kIOReturnSuccess : kIOReturnNotFound;
    }
    if (cmd == 0x2001 && gAgdcClientAck) {
        if (!in || inSize != 4) return kIOReturnBadArgument;
        OSAddAtomic64(1, &gAgdcClientSet);
        return kIOReturnSuccess;
    }
    if (cmd == NVK5_CMD_LINKCONFIG || cmd == NVK5_CMD_FBCAPEX) {
        AgdcHeads view;
        outputs.snapshot(view);
#ifdef NMX_XEGFX
        if (cmd == NVK5_CMD_FBCAPEX && xegfxFbcapexAnswer(outputs, view, in, inSize, out, outSize)) return kIOReturnSuccess;
#endif
        if (gAgdcK5) {
            IOReturn k5 = nvdaK5Answer(outputs, view, cmd, in, inSize, out, outSize);
            if (k5 != kIOReturnUnsupported) return k5;
        }
    }
    OSAddAtomic64(1, &gAgdcUnsupported);
    __atomic_store_n(&gAgdcLastRefused, (int)cmd, __ATOMIC_RELAXED);
    int logged = OSIncrementAtomic(&gAgdcLogged);
    if (logged < 40) FBLOG("AGDC: command %#x (in %lu bytes) -> Unsupported [%d/40]", cmd, inSize, logged + 1);
    return kIOReturnUnsupported;
}

static int gAgdcState = 0; static NVDADeviceControl *gAgdc = nullptr; static thread_call_t gAgdcCall = nullptr; static int gAgdcWant = 0;
// The loader has already matched the PCI device. Never choose another
// device by walking up from the first global framebuffer match.
static IOService *gAgdcProvider;
static bool agdcAcceptProvider(IOService *pci)
{
    if (!pci || pci->isInactive() || !pci->metaCast("IOPCIDevice")) return false;
    OSObject *o = pci->copyProperty("vendor-id");
    OSData *data = OSDynamicCast(OSData, o);
    uint16_t vendor = 0;
    if (data && data->getLength() >= sizeof vendor) memcpy(&vendor, data->getBytesNoCopy(), sizeof vendor);
    OSSafeReleaseNULL(o);
    return vendor == AGDC_VENDOR_ID;
}

static SInt32 gAgdcBusy = 0;
static void nvdaAgdcWorkBody(void);
static void nvdaAgdcWork(thread_call_param_t, thread_call_param_t)
{
    OSIncrementAtomic(&gAgdcBusy); nvdaAgdcWorkBody(); OSDecrementAtomic(&gAgdcBusy);
}
static void nvdaAgdcWorkBody(void)
{
    if (gAgdcWant == 1 && !gAgdc) {
        NVDADeviceControl *d = OSTypeAlloc(NVDADeviceControl);
        if (!d) { gAgdcState = -2; return; }
        if (!d->init(nullptr)) { gAgdcState = -3; d->release(); return; }
        IOLockLock(gAgdcLock);
        IOService *pci = gAgdcProvider;
        if (pci) pci->retain();
        IOLockUnlock(gAgdcLock);
        d->outputs.pci = pci;
        if (!pci || pci->isInactive()) { gAgdcState = -1; d->release(); return; }
        d->outputs.refresh(true);
        const unsigned count = d->outputs.heads.count;
        if (!count) { gAgdcState = -1; FBLOG("AGDC: no unambiguous framebuffer yet"); d->release(); return; }
        if (!d->attach(pci)) { gAgdcState = -4; FBLOG("AGDC: attach(%s) failed", pci->getName()); d->release(); return; }
        if (!d->start(pci)) { gAgdcState = -5; FBLOG("AGDC: AppleGraphicsDeviceControl::start failed"); d->detach(pci); d->release(); return; }
        gAgdc = d; gAgdcState = 1;
        FBLOG("AGDC: UP on %s with %u framebuffer slot(s)", pci->getName(), count);
    } else if (gAgdcWant == 0 && gAgdc) {
        NVDADeviceControl *d = gAgdc; gAgdc = nullptr;
        bool ok = d->terminate(kIOServiceRequired | kIOServiceSynchronous); d->release(); gAgdcState = 2;
        FBLOG("AGDC: terminate -> %d (a reboot is the certain way back; this is the polite one)", ok);
    }
}
static int nvrmfb_agdc_sysctl SYSCTL_HANDLER_ARGS
{
    int v = gAgdcState; int err = sysctl_handle_int(oidp, &v, 0, req);
    if (err || !req->newptr) return err;
    if (v != 0 && v != 1) return EINVAL;
#ifdef NMX_XEGFX
    // a terminated client on the live iGPU is the FLR risk the XeGfx notes warn about: up only, a reboot takes it down
    if (v == 0) return EPERM;
#endif
    gAgdcWant = v;
    if (!gAgdcCall) return ENOMEM;
    thread_call_enter(gAgdcCall); return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, nvrmfb_agdc, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, NULL, 0, nvrmfb_agdc_sysctl, "I",
            "write 1 = create our AppleGraphicsDeviceControl object, 0 = terminate it; reads the state (1 UP, <0 failed step)");
SYSCTL_QUAD(_debug, OID_AUTO, nvrmfb_agdc_cmds,    CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcCmds,        "AGDC vendor calls received");
SYSCTL_QUAD(_debug, OID_AUTO, nvrmfb_agdc_refused, CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcUnsupported, "AGDC vendor calls answered Unsupported");
SYSCTL_INT (_debug, OID_AUTO, nvrmfb_agdc_last_refused, CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcLastRefused, 0, "last AGDC command refused");
SYSCTL_INT (_debug, OID_AUTO, nvrmfb_agdc_k5,      CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gAgdcK5,     0, "K5: 1 = answer kAGDCLinkConfig + plane-scaler capabilities (0 after every boot)");
SYSCTL_QUAD(_debug, OID_AUTO, nvrmfb_agdc_k5_link, CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcK5Link,    "K5: kAGDCLinkConfig queries answered");
SYSCTL_QUAD(_debug, OID_AUTO, nvrmfb_agdc_k5_caps, CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcK5Caps,    "K5: plane-scaler capability queries answered");
SYSCTL_INT (_debug, OID_AUTO, nvrmfb_agdc_k5_why,  CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcK5Why,  0, "K5: why the last K5 query was not answered");
static int nvdaAgdcMapRead SYSCTL_HANDLER_ARGS
{
    char copy[kAgdcFBMapBytes];
    IOLockLock(gAgdcLock);
    memcpy(copy, gAgdcFBMap, sizeof copy);
    IOLockUnlock(gAgdcLock);
    return sysctl_handle_string(oidp, copy, sizeof copy, req);
}
SYSCTL_PROC(_debug, OID_AUTO, nvrmfb_agdc_fbmap, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0,
            nvdaAgdcMapRead, "A", "the slot table our 0x980 reports: n, then [i]id per IOFBDependentIndex");
SYSCTL_INT (_debug, OID_AUTO, nvrmfb_agdc_client_ack, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gAgdcClientAck, 0, "1 = accept WindowServer's 0x2001 client set");
SYSCTL_QUAD(_debug, OID_AUTO, nvrmfb_agdc_client_set, CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcClientSet, "0x2001 client-set calls accepted");
#ifdef NMX_XEGFX
SYSCTL_INT (_debug, OID_AUTO, xegfx_agdc_scaled, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gAgdcScaled, 0, "1 = in a scaled mode the plane-scaler answer gives the picture's size (default; boot-arg xegfxagdc_scaled=0 turns it off at load; asked at login and mode changes)");
SYSCTL_INT (_debug, OID_AUTO, xegfx_agdc_bgra, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &nvk5_bgra, 0, "1 = the plane-scaler answer says the plane shows BGRA (boot-arg xegfxagdc_bgra sets it at load; asked at login and mode changes)");
SYSCTL_INT (_debug, OID_AUTO, nvrmfb_agdc_fbcapex, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gAgdcFbcapex, 0, "colour stages announced: 1 matrix, 2 gamma, 4 linearization, -1 what the framebuffer offers (needs K5; boot-arg xegfxagdc_fbcapex sets it at load)");
SYSCTL_INT (_debug, OID_AUTO, nvrmfb_agdc_fbcapex_asked, CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcFbcapexAsked, 0, "bit t = a 0x711 request named type t");
SYSCTL_INT (_debug, OID_AUTO, nvrmfb_agdc_fbcapex_served, CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcFbcapexServed, 0, "bit t = a 0x711 request for type t answered by the fbcapex switch");
#endif
SYSCTL_QUAD(_debug, OID_AUTO, nvrmfb_agdc_rescans, CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcRescans, "slot-table rescans done while answering 0x980 (a framebuffer that started after boot)");
SYSCTL_INT (_debug, OID_AUTO, nvrmfb_agdc_maxfb,   CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcMaxFBOut, 0, "maxFramebuffers in our last 0x980 reply (0 = never asked)");
SYSCTL_INT (_debug, OID_AUTO, nvrmfb_agdc_k5_asked, CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcK5Asked, 0, "bit i = a 0x921/0x711 named index i");
SYSCTL_INT (_debug, OID_AUTO, nvrmfb_agdc_k5_link_mask, CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcK5LinkMask, 0, "bit i = kAGDCLinkConfig answered for index i");
SYSCTL_INT (_debug, OID_AUTO, nvrmfb_agdc_k5_caps_mask, CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcK5CapsMask, 0, "bit i = the plane-scaler capability answered for index i");
SYSCTL_INT (_debug, OID_AUTO, nvrmfb_agdc_k5_last_refused_idx, CTLFLAG_RD | CTLFLAG_LOCKED, &gAgdcK5LastRefusedIdx, 0, "the index the last BADARG/NOTFOUND refusal named (-1 none); an Unsupported 0x711 type shows in k5_asked only");
static void nvdaAgdcRemoveSysctl(void)
{
    sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc); sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_cmds);
    sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_refused); sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_last_refused);
    sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_k5); sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_k5_link);
    sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_k5_caps); sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_k5_why);
    sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_fbmap); sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_maxfb);
    sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_rescans);
    sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_k5_asked); sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_k5_link_mask);
    sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_k5_caps_mask); sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_k5_last_refused_idx);
    sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_client_ack); sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_client_set);
#ifdef NMX_XEGFX
    sysctl_unregister_oid(&sysctl__debug_xegfx_agdc_bgra); sysctl_unregister_oid(&sysctl__debug_xegfx_agdc_scaled);
    sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_fbcapex); sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_fbcapex_asked);
    sysctl_unregister_oid(&sysctl__debug_nvrmfb_agdc_fbcapex_served);
#endif
}
static void nvdaAgdcInstallSysctl(void)
{
    sysctl_register_oid(&sysctl__debug_nvrmfb_agdc); sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_cmds);
    sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_refused); sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_last_refused);
    sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_k5); sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_k5_link);
    sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_k5_caps); sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_k5_why);
    sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_fbmap); sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_maxfb);
    sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_rescans);
    sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_k5_asked); sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_k5_link_mask);
    sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_k5_caps_mask); sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_k5_last_refused_idx);
    sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_client_ack); sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_client_set);
#ifdef NMX_XEGFX
    sysctl_register_oid(&sysctl__debug_xegfx_agdc_bgra); sysctl_register_oid(&sysctl__debug_xegfx_agdc_scaled);
    sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_fbcapex); sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_fbcapex_asked);
    sysctl_register_oid(&sysctl__debug_nvrmfb_agdc_fbcapex_served);
#endif
}

class NVDAGDCLoader : public IOService {
    OSDeclareDefaultStructors(NVDAGDCLoader)
    bool fOwnsProvider = false;
public:
    virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    virtual void stop(IOService *provider) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(NVDAGDCLoader, IOService)
bool NVDAGDCLoader::start(IOService *provider)
{
#ifndef NMX_XEGFX
    { if (nvrm_driver_off()) return false; }
#else
    // installed but idle unless this boot asked for XeGfx
    { int on = 0; if (!PE_parse_boot_argn("xegfxboot", &on, sizeof on) || on != 1) return false; }
#endif
    if (!agdcAcceptProvider(provider) || !IOService::start(provider)) return false;
    // One system-wide set of sysctls. Keep a second loader from redirecting it.
    IOLockLock(gAgdcLock);
    fOwnsProvider = !gAgdcProvider && !gAgdcCall;
    if (fOwnsProvider) { provider->retain(); gAgdcProvider = provider; }
    IOLockUnlock(gAgdcLock);
    if (!fOwnsProvider) return false;
    gAgdcCall = thread_call_allocate_with_options(nvdaAgdcWork, nullptr, THREAD_CALL_PRIORITY_HIGH, THREAD_CALL_OPTIONS_ONCE);
    if (!gAgdcCall) {
        IOLockLock(gAgdcLock);
        gAgdcProvider = nullptr;
        fOwnsProvider = false;
        IOLockUnlock(gAgdcLock);
        provider->release();
        return false;
    }
#ifdef NMX_XEGFX
    { int v = 0; if (PE_parse_boot_argn("xegfxagdc_bgra", &v, sizeof v)) nvk5_bgra = v != 0; }
    { int v = 0; if (PE_parse_boot_argn("xegfxagdc_scaled", &v, sizeof v)) gAgdcScaled = v != 0; }
    { int v = 0; if (PE_parse_boot_argn("xegfxagdc_fbcapex", &v, sizeof v)) gAgdcFbcapex = v & 7; }   // <wtl> 0: off </wtl>
#endif
    nvdaAgdcInstallSysctl(); FBLOG("loaded; idle until `sysctl debug.%s=1`", sysctl__debug_nvrmfb_agdc.oid_name); return true;
}
void NVDAGDCLoader::stop(IOService *provider)
{
    if (!fOwnsProvider) { IOService::stop(provider); return; }
    nvdaAgdcRemoveSysctl();
    if (gAgdcCall) {
        thread_call_cancel(gAgdcCall); int spins = 0;
        while (gAgdcBusy && spins++ < 200) IOSleep(10);
        if (gAgdcBusy) FBLOG("stop: the worker is STILL running after 2 s — leaving its thread call allocated rather than freeing it under it");
        else { thread_call_free(gAgdcCall); gAgdcCall = nullptr; }
    }
    if (gAgdc && !gAgdcBusy) { gAgdcWant = 0; nvdaAgdcWorkBody(); }
    IOLockLock(gAgdcLock);
    gAgdcProvider = nullptr;
    fOwnsProvider = false;
    IOLockUnlock(gAgdcLock);
    provider->release();
    IOService::stop(provider);
}
