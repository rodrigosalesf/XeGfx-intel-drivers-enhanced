// SPDX-License-Identifier: BSD-2-Clause
// Compile the production XeHost importer with counter-only Vulkan entry points
// and declared IOSurface boundaries inside a larger, real C allocation.
#include <CoreFoundation/CoreFoundation.h>
#include <IOSurface/IOSurface.h>
#include <assert.h>
#include <mach-o/dyld.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum Fault { None, HostFail, Incompatible, CreateFail, TooBig, AllocFail, BindFail };
static struct Surface {
    _Alignas(4096) uint8_t backing[16384];
    uint8_t *start;
    size_t size;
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
#define CFRetain hold
#define CFRelease drop_ref
#define IOSurfaceGetBaseAddress(s) (surf(s)->start)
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
        surfaces[i].size=8192;
    }
    xehost_surface=&surfaces[0];
    return (XeHost){ .on=true, .dev=(VkDevice)(uintptr_t)1, .align=4096, .hostTypes=1,
        .HostProps=host_props, .CreateBuffer=create, .DestroyBuffer=destroy, .AllocateMemory=alloc,
        .FreeMemory=release, .BindBufferMemory=bind, .GetBufferMemoryRequirements=needs };
}
static void finish(XeHost *h) {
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
int main(void) {
    invalid_cases();
    import_failures();
    lifetime();
    verify("acquiring or evicting a target is not a completed copy",xehost_copies==0);
    for (uint32_t i=0;i<_dyld_image_count();i++) {
        const char *name = _dyld_get_image_name(i);
        if (name && (strstr(name, "NVMTLDriverXe") || strstr(name, "/nvmtl-xe/"))) return 2;
    }
    printf("XeHost: %u cases, %u failures, no XeGfx runtime mapped\n",tests,bad);
    return bad != 0;
}
