// SPDX-License-Identifier: BSD-2-Clause
// Compile the production XeHost importer with counter-only Vulkan entry points
// and declared IOSurface boundaries inside a larger, real C allocation.
#include <CoreFoundation/CoreFoundation.h>
#include <IOSurface/IOSurface.h>
#include <assert.h>
#include <mach-o/dyld.h>
#include <stdint.h>
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum Fault { None, HostFail, Incompatible, CreateFail, TooBig, AllocFail, BindFail };
static struct Surface {
    _Alignas(4096) uint8_t backing[16384];
    uint8_t *start;
    size_t size;
    uint32_t id;
    int refs;
} surfaces[33];
static struct {
    enum Fault failure;
    unsigned imports, invalid, created, destroyed, allocated, freed;
    unsigned retains, releases, live;
    size_t size;
} t;
static struct Surface *surf(const void *p) {
    for (size_t j=0; j<33; j++) if (p == &surfaces[j]) return &surfaces[j];
    abort();
}
static const void *hold(const void *p) {
    surf(p)->refs++; t.retains++; t.live++;
    return p;
}
static void drop_ref(const void *p) {
    assert(surf(p)->refs > 0);
    surf(p)->refs--; t.releases++; t.live--;
}
#include <sys/sysctl.h>
#include <time.h>
#include <dispatch/dispatch.h>
static uint32_t pressure = DISPATCH_MEMORYPRESSURE_NORMAL;
static int denied;
static unsigned probes;
static uint64_t clock_ns = 100;
static int sample_pressure(const char *key, void *out, size_t *size, const void *write, size_t n) {
    assert(!strcmp(key,"kern.memorystatus_vm_pressure_level") && *size==sizeof pressure && !write && !n);
    probes++;
    if (denied) return -1;
    memcpy(out,&pressure,sizeof pressure);
    return 0;
}
#define sysctlbyname sample_pressure
#define clock_gettime_nsec_np(clock) (clock_ns)
#define CFRetain hold
#define CFRelease drop_ref
#define IOSurfaceGetBaseAddress(s) (surf(s)->start)
#define IOSurfaceGetID(s) (surf(s)->id)
#define IOSurfaceGetAllocSize(s) (surf(s)->size)
#include "video/src/xehost.c"

static VkResult host_props(VkDevice d, VkExternalMemoryHandleTypeFlagBits type,
                           const void *p, VkMemoryHostPointerPropertiesEXT *hp) {
    struct Surface *s=surf(xehost_surface);
    t.imports++;
    if (p != s->start) t.invalid++;
    hp->memoryTypeBits = t.failure == Incompatible ? 2u : 1u;
    return t.failure == HostFail ? VK_ERROR_INVALID_EXTERNAL_HANDLE : VK_SUCCESS;
}
static VkResult create(VkDevice d,const VkBufferCreateInfo *info,const VkAllocationCallbacks *a,VkBuffer *buf) {
    struct Surface *s=surf(xehost_surface);
    if (info->size > s->size || !info->size || info->size % 4096) t.invalid++;
    t.size=info->size;
    if (t.failure == CreateFail) return VK_ERROR_OUT_OF_HOST_MEMORY;
    t.created++;
    *buf=(VkBuffer)(uintptr_t)t.created;
    return VK_SUCCESS;
}
static void destroy(VkDevice d, VkBuffer b, const VkAllocationCallbacks *a) { assert(b); t.destroyed++; }
static void needs(VkDevice d,VkBuffer b,VkMemoryRequirements *r) {
    *r=(VkMemoryRequirements){.size=t.size+(t.failure == TooBig), .alignment=4096, .memoryTypeBits=1};
}
static VkResult alloc(VkDevice d,const VkMemoryAllocateInfo *i,const VkAllocationCallbacks *a,VkDeviceMemory *m) {
    assert(i->memoryTypeIndex==0 && i->allocationSize==t.size);
    if (t.failure == AllocFail) return VK_ERROR_OUT_OF_HOST_MEMORY;
    t.allocated++;
    *m=(VkDeviceMemory)(uintptr_t)t.allocated;
    return VK_SUCCESS;
}
static void release(VkDevice d,VkDeviceMemory m,const VkAllocationCallbacks *a) { assert(m); t.freed++; }
static VkResult bind(VkDevice d,VkBuffer b,VkDeviceMemory m,VkDeviceSize o) {
    assert(b && m && !o);
    return t.failure == BindFail ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;
}
static XeHost fixture(void) {
    memset(&t,0,sizeof t);
    for (unsigned i=0; i<33; i++) {
        assert(!surfaces[i].refs);
        surfaces[i].start=surfaces[i].backing;
        surfaces[i].id=i+1;
        surfaces[i].size=8192;
    }
    xehost_surface=&surfaces[0];
    return (XeHost){ .on=true, .dev=(VkDevice)(uintptr_t)1, .align=4096, .hostTypes=1,
        .HostProps=host_props, .CreateBuffer=create, .DestroyBuffer=destroy, .AllocateMemory=alloc,
        .FreeMemory=release, .BindBufferMemory=bind, .GetBufferMemoryRequirements=needs };
}
static void finish(XeHost *h) {
    size_t capacity=0;
    for (unsigned i=0;i<33;i++) capacity+=surfaces[i].refs*surfaces[i].size;
    assert(capacity==h->cachedBytes && capacity<=256u*1024*1024);
    xehost_surface=NULL;
    xehost_close(h);
    assert(t.live==0 && t.retains==t.releases && t.created==t.destroyed && t.allocated==t.freed);
}
static unsigned tests, bad;
static void verify(const char *what, bool pass) {
    tests++;
    if (!pass) {
        bad++;
        fprintf(stderr,"FAIL %s imports=%u invalid=%u allocation=%zu\n",what,t.imports,t.invalid,t.size);
    }
}
static void invalid_cases(void) {
    static const char *names[]={
        "Y short", "UV short", "UV overlaps Y", "unaligned UV", "not enabled",
        "no surface", "UV past allocation", "round-up past allocation", "round-down before allocation",
        "odd X", "odd Y", "X not representable", "unsupported sample size",
        "Y rowLength exceeds 32 bits", "UV rowLength exceeds 32 bits", "UV span overflow"
    };
    for (unsigned j=0; j<sizeof names/sizeof names[0];j++) {
        XeHost h=fixture();
        struct Surface *s=&surfaces[0];
        uint8_t *y=s->backing,*uv=y+4096;
        size_t ys=256, us=512;
        unsigned x=2, y0=4, height=15, bytes=2;
        switch (j) {
        case 0:ys=128;break;
        case 1:us=128;break;
        case 2:uv=y+1024;break;
        case 3:uv+=2;break;
        case 4:h.on=false;break;
        case 5:xehost_surface=NULL;break;
        case 6:s->size=4096;break;
        case 7:s->size=8000;break;
        case 8:y+=64;s->start=y;break;
        case 9:x=1;break;
        case 10:y0=3;break;
        case 11:x=0x80000000u;break;
        case 12:bytes=3;ys=240;us=384;break;
        case 13:ys=(size_t)1<<33;height=1;break;
        case 14:us=(size_t)1<<34;height=1;break;
        case 15:us=(size_t)1<<63;height=5;break;
        }
        VkBufferImageCopy copy[2],before[2];
        memset(copy,0x36,sizeof copy); memcpy(before,copy,sizeof copy);
        VkBuffer b=xehost_target(&h,y,ys,uv,us,x,y0,65,height,bytes,copy);
        verify(names[j],!b && !t.imports && !t.invalid && !memcmp(copy,before,sizeof copy));
        finish(&h);
    }
}
static void import_failures(void) {
    for (enum Fault f=HostFail; f<=BindFail; f++) {
        XeHost h=fixture();
        uint8_t *y=surfaces[0].backing;
        VkBufferImageCopy copy[2],before[2];
        memset(copy,0x36,sizeof copy); memcpy(before,copy,sizeof copy);
        t.failure=f;
        VkBuffer b=xehost_target(&h,y,256,y+4096,512,2,4,65,15,1,copy);
        verify("import failure leaves fallback intact",!b && !t.invalid && !t.live &&
            !memcmp(copy,before,sizeof copy) && t.created==t.destroyed && t.freed==t.allocated);
        finish(&h);
    }
}
static void lifetime(void) {
    for (unsigned bytes=1; bytes<=2; bytes++) {
        XeHost h=fixture();
        unsigned frames=0;
        for (unsigned j=0;j<4096;j++) {
            struct Surface *s=&surfaces[j%33];
            xehost_surface=s;
            uint8_t *y=s->backing;
            VkBufferImageCopy copy[2]={0};
            VkBuffer a=xehost_target(&h,y,256,y+4096,512,2,4,65,15,bytes,copy);
            unsigned imports=t.imports;
            VkBuffer b=xehost_target(&h,y,256,y+4096,512,2,4,65,15,bytes,copy);
            if (!a || b!=a || t.live>XEHOST_MAX || t.invalid || t.imports!=imports ||
                copy[0].bufferOffset!=0 || copy[1].bufferOffset!=4096 ||
                copy[0].bufferRowLength!=256/bytes || copy[1].bufferRowLength!=512/(2*bytes) ||
                copy[0].imageExtent.width!=65 || copy[0].imageExtent.height!=15 ||
                copy[1].imageExtent.width!=33 || copy[1].imageExtent.height!=8 ||
                copy[1].imageOffset.x!=1 || copy[1].imageOffset.y!=2) break;
            frames+=2;
        }
        verify("bounded repeated IOSurface import and eviction",frames==8192);
        finish(&h);
    }
}
static VkBuffer frame(XeHost *h, unsigned index, VkBufferImageCopy c[2]) {
    struct Surface *s=&surfaces[index];
    xehost_surface=s;
    return xehost_target(h,s->start,256,s->start+4096,512,2,4,65,15,2,c);
}

static void wrappers(void) {
    XeHost h=fixture();
    VkBufferImageCopy c[2]={0};
    VkBuffer original=frame(&h,0,c);
    surfaces[1].id=surfaces[0].id;
    surfaces[1].start=surfaces[0].start;
    verify("distinct wrapper, same retained mapping",original && frame(&h,1,c)==original &&
           t.imports==1 && t.live==1 && h.cachedBytes==8192 && surfaces[0].refs==1 && !surfaces[1].refs);
    surfaces[2].id=surfaces[0].id;
    verify("same ID, different mapping",frame(&h,2,c)!=original && surfaces[2].refs==1);
    surfaces[3].start=surfaces[0].start;
    verify("same mapping, different ID",frame(&h,3,c)!=original && surfaces[3].refs==1);
    surfaces[4].start=surfaces[0].start;
    surfaces[4].id=surfaces[0].id;
    surfaces[4].size=12288;
    verify("different allocation charge",frame(&h,4,c)!=original && surfaces[4].refs==1);
    // The same backing may be imported for a smaller visible region.
    // Keep a short import separate from a longer one at the same base.
    xehost_surface=&surfaces[0];
    VkBuffer shorter=xehost_target(&h,surfaces[0].start,64,surfaces[0].start+1024,64,0,0,32,8,1,c);
    verify("same ID and base, different span",shorter && shorter!=original &&
           surfaces[0].refs==2 && frame(&h,0,c)==original);
    finish(&h);

    h=fixture();
    surfaces[0].id=surfaces[1].id=0;
    surfaces[1].start=surfaces[0].start;
    original=frame(&h,0,c);
    verify("unknown IDs cannot merge wrappers",original && frame(&h,1,c)!=original && t.live==2);
    verify("exact live wrapper still hits",frame(&h,0,c)==original && t.live==2);
    finish(&h);

    h=fixture();
    for (unsigned i=0;i<XEHOST_MAX;++i) assert(frame(&h,i,c));
    surfaces[25].start=surfaces[0].start;
    surfaces[25].id=surfaces[0].id;
    assert(frame(&h,25,c) && frame(&h,24,c));
    verify("wrapper refreshes LRU without retaining a second object",
           t.imports==XEHOST_MAX+1 && surfaces[0].refs==1 && !surfaces[1].refs && !surfaces[25].refs);
    finish(&h);
}

static void trim(void) {
    VkBufferImageCopy c[2]={0};
    XeHost h=fixture();
    probes=0;
    VkBuffer first=frame(&h,0,c);
    for (unsigned i=1;i<XEHOST_MAX;i++) assert(frame(&h,i,c));
    verify("normal keeps full budget with a single poll",first && t.live==24 && probes==1);
    pressure=DISPATCH_MEMORYPRESSURE_WARN;
    clock_ns+=999999999;
    assert(frame(&h,21,c));
    verify("no polling per frame",probes==1 && t.live==24);
    clock_ns++;
    VkBuffer again=frame(&h,0,c);
    verify("trim on cache hit, keeping current and recent pictures",
           again==first && probes==2 && t.live==6 && t.imports==24 && surfaces[21].refs && !surfaces[1].refs);
    for (unsigned i=0;i<12;i++) assert(frame(&h,i,c));
    verify("warning admits at most six entries",t.live==6 && h.cachedBytes==6*8192);
    pressure=DISPATCH_MEMORYPRESSURE_CRITICAL;
    clock_ns+=1000000000;
    for (unsigned i=0;i<8;i++) assert(frame(&h,i,c));
    verify("only current direct output remains in critical state",
           t.live==1 && surfaces[7].refs && h.cachedBytes==8192);
    denied=1;
    clock_ns+=1000000000;
    assert(frame(&h,9,c));
    verify("an unavailable observation retains the last limit",t.live==1 && surfaces[9].refs);
    denied=0;
    pressure=DISPATCH_MEMORYPRESSURE_NORMAL;
    clock_ns+=1000000000;
    for (unsigned i=0;i<XEHOST_MAX;i++) assert(frame(&h,i,c));
    verify("recover count and bytes with no failed imports",t.live==24 && !h.refused && h.cachedBytes==24*8192);
    finish(&h);

    h=fixture();
    const size_t chunk=24u<<20;
    uint8_t *mem=mmap(NULL,chunk*4,PROT_READ|PROT_WRITE,MAP_ANON|MAP_PRIVATE,-1,0);
    assert(mem!=MAP_FAILED);
    for (unsigned i=0;i<4;i++) { surfaces[i].start=mem+i*chunk; surfaces[i].size=chunk; }
    pressure=DISPATCH_MEMORYPRESSURE_WARN;
    for (unsigned i=0;i<4;i++) assert(frame(&h,i,c));
    verify("warn charges full 24 MiB per surface",t.live==2 && h.cachedBytes==2*chunk);
    finish(&h);
    assert(!munmap(mem,chunk*4));
    pressure=DISPATCH_MEMORYPRESSURE_NORMAL;
}

static void budget(void) {
    // The import is small but retaining the surface keeps its *whole*
    // allocation live. Reserve virtual address space only. No GPU touches it.
    const size_t mib=1u<<20, chunk=24*mib, span=12*chunk;
    uint8_t *mem=mmap(NULL,span,PROT_READ|PROT_WRITE,MAP_ANON|MAP_PRIVATE,-1,0);
    assert(mem!=MAP_FAILED);
    XeHost h=fixture();
    VkBufferImageCopy c[2]={0};
    for (unsigned i=0;i<12;i++) {
        surfaces[i].start=mem+i*chunk;
        surfaces[i].size=chunk;
    }
    for (unsigned i=0;i<10;i++) assert(frame(&h,i,c));
    assert(frame(&h,0,c) && frame(&h,10,c) && frame(&h,11,c));
    verify("charge full allocation, preserve recent import",t.live==10 && t.imports==12 &&
           surfaces[0].refs==1 && surfaces[1].refs==0 && surfaces[2].refs==0 && surfaces[11].refs==1);
    finish(&h);

    h=fixture();
    for (unsigned i=0;i<12;i++) {
        surfaces[i].start=mem+i*chunk;
        surfaces[i].size=chunk;
    }
    for (unsigned i=0;i<4;i++) assert(frame(&h,i,c));
    surfaces[4].size=8*chunk;
    assert(frame(&h,4,c));
    verify("evict multiple imports for a larger surface",t.live==3 && !surfaces[0].refs &&
           !surfaces[1].refs && surfaces[2].refs && surfaces[3].refs && surfaces[4].refs);
    finish(&h);

    h=fixture();
    surfaces[0].start=mem;
    surfaces[0].size=256*mib+4096;
    VkBufferImageCopy before[2];
    memset(c,0xc1,sizeof c);
    memcpy(before,c,sizeof c);
    unsigned declined=0;
    for (unsigned i=0;i<12;i++) declined+=!frame(&h,0,c);
    verify("oversized allocation falls back without poisoning later imports",
           declined==12 && h.on && !h.refused && !t.live && !t.imports && !memcmp(before,c,sizeof c));
    surfaces[0].size=256*mib;
    verify("exact budget is admitted",frame(&h,0,c) && t.live==1 && t.imports==1);
    surfaces[1].size=8192;
    t.failure=HostFail;
    verify("unsupported host leaves hot entries intact",!frame(&h,1,c) && t.live==1 && surfaces[0].refs==1);
    t.failure=None;
    verify("admit after a failed import",frame(&h,1,c) && t.live==1 && !surfaces[0].refs && surfaces[1].refs);
    finish(&h);
    assert(!munmap(mem,span));
}

int main(void) {
    invalid_cases();
    import_failures();
    lifetime();
    wrappers();
    budget();
    trim();
    verify("acquiring or evicting a target is not a completed copy",xehost_copies==0);
    for (uint32_t i=0;i<_dyld_image_count();i++) {
        const char *name = _dyld_get_image_name(i);
        if (name && (strstr(name, "NVMTLDriverXe") || strstr(name, "/nvmtl-xe/"))) return 2;
    }
    printf("XeHost: %u cases, %u failures, no XeGfx runtime mapped\n",tests,bad);
    return bad != 0;
}
