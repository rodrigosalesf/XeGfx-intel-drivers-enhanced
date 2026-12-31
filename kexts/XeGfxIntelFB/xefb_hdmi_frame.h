// SPDX-License-Identifier: BSD-2-Clause
// Private synchronous XeGfxAccel -> IntelFB ABI. The producer owns the
// mapping until return. Never queue a pointer or retain an IOSurface here.
#pragma once
namespace XeHDMI {
// An opt-in test personality can expose the manual controls without
// modifying EFI or NVRAM. An explicit boot value always takes precedence.
inline bool requested(IOService *service) {
    int v=0;
    if (PE_parse_boot_argn("xeintelfbhdmimirror",&v,sizeof v)) return v==1;
    return service && service->getProperty("XeGfxHDMILab")==kOSBooleanTrue;
}
struct Frame {
    const void *pixels;
    uint64_t bytes;
    uint32_t width, height, pitch, format;
    bool valid() const {
        return pixels && width==1920 && height==1080 && format==0x42475241 &&
               pitch>=7680 && pitch<=131072 && !(pitch&3) &&
               bytes>=uint64_t(pitch)*height;
    }
};
static_assert(sizeof(Frame)==32,"xgHDMIFrameV1");

// This is the Intel panel transaction only. No forwarding of unfinished
// producers, other heads, tiled memory or implicit reinterpretation of YUV.
inline bool send(IOService *fb,Frame frame,bool completed,bool tiled,unsigned head) {
    if (!fb || !completed || tiled || head!=4 || !frame.valid()) return false;
    const OSSymbol *name=OSSymbol::withCStringNoCopy("xgHDMIFrameV1");
    if (!name) return false;
    const bool ok=fb->callPlatformFunction(name,false,&frame,nullptr,nullptr,nullptr)==kIOReturnSuccess;
    name->release();
    return ok;
}
}
