// SPDX-License-Identifier: BSD-2-Clause
// Thread context only, outside the framebuffer power lock. The resident
// owns the GGTT allocator and invalidation. Never fall back to a fixed VA.
#pragma once
#include "xefb_hdmi_frame.h"
#include "xefb_hdmi_mirror.h"

namespace XeHDMI { namespace Adlp {
struct Scanout {
    IOBufferMemoryDescriptor *memory=nullptr;
    IOMemoryMap *mapping=nullptr;
    IOService *resident=nullptr;
    uint8_t *pixels=nullptr;
    uint64_t offset=0;
    bool wired=false, pinned=false;

    bool reserve(IOService *xe,bool bars) {
        if (!xe || memory) return false;
        constexpr unsigned bytes=Mirror::Bytes, count=bytes/4096;
        constexpr uint64_t mask=0x7ffffff000ull;
        memory=IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task,kIODirectionInOut,bytes,mask);
        if (!memory || memory->prepare()!=kIOReturnSuccess) return false;
        wired=true;
        mapping=memory->createMappingInTask(kernel_task,0,kIOMapAnywhere|kIOMapWriteCombineCache);
        if (!mapping || mapping->getLength()<bytes || !mapping->getVirtualAddress()) return false;
        pixels=reinterpret_cast<uint8_t *>(mapping->getVirtualAddress());
        bzero(pixels,bytes);
        if (bars) {
            const uint32_t rgb[]={0xffffffff,0xffffff00,0xff00ffff,0xff00ff00,
                                  0xffff00ff,0xffff0000,0xff0000ff,0xff000000};
            auto *dst=reinterpret_cast<uint32_t *>(pixels);
            for (unsigned y=0;y<1080;++y)
                for (unsigned x=0;x<1920;++x) dst[y*1920+x]=rgb[x/240];
        }
        __asm__ __volatile__("sfence" ::: "memory");
        constexpr size_t size=count*sizeof(uint64_t);
        auto *pages=static_cast<uint64_t *>(IOMalloc(size));
        if (!pages) return false;
        bool valid=true;
        for (unsigned i=0;i<count;++i) {
            IOByteCount len=0;
            pages[i]=memory->getPhysicalSegment(IOByteCount(i)<<12,&len,kIOMemoryMapperNone);
            if (!pages[i] || (pages[i]&~mask) || len<4096) { valid=false; break; }
        }
        struct { unsigned long long off; int err; } result={0,19};
        const OSSymbol *map=OSSymbol::withCStringNoCopy("xgScanoutMap");
        const bool ok=valid && map && xe->callPlatformFunction(map,false,pages,(void *)(uintptr_t)count,
                          (void *)(uintptr_t)0xff,&result)==kIOReturnSuccess && !result.err;
        if (map) map->release();
        IOFree(pages,size);
        if (!ok) return false;
        resident=xe;
        resident->retain();
        pinned=true;
        offset=result.off;
        return true;
    }
    // Do not unwind a single reference on an unconfirmed unmap. The same
    // resident and the same allocation are needed to retry a manual stop.
    bool release() {
        if (pinned) {
            int error=19;
            const OSSymbol *unmap=OSSymbol::withCStringNoCopy("xgScanoutUnmap");
            const bool ok=unmap && resident->callPlatformFunction(unmap,false,(void *)(uintptr_t)offset,
                              nullptr,nullptr,&error)==kIOReturnSuccess && !error;
            if (unmap) unmap->release();
            if (!ok) return false;
            resident->release();
        }
        if (mapping) mapping->release();
        if (wired) memory->complete();
        if (memory) memory->release();
        *this={};
        return true;
    }
    bool write(const Frame &f,uint32_t address) {
        if (!pinned || !pixels || !f.valid() ||
            (address!=offset && address!=offset+Mirror::Slot)) return false;
        const auto *src=static_cast<const uint8_t *>(f.pixels);
        auto *dst=pixels+(address-offset);
        if (f.pitch==Mirror::Pitch) memcpy(dst,src,Mirror::Height*Mirror::Pitch);
        else for (unsigned y=0;y<Mirror::Height;++y)
            memcpy(dst+y*Mirror::Pitch,src+y*f.pitch,Mirror::Pitch);
        __asm__ __volatile__("sfence" ::: "memory");
        return true;
    }
};
} } // namespace XeHDMI::Adlp
