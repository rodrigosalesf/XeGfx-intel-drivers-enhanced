#include "xehost.h"
#include <CoreFoundation/CoreFoundation.h>
#include <IOSurface/IOSurface.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <dispatch/dispatch.h>
#include <sys/sysctl.h>
#include <time.h>

_Thread_local const void *xehost_surface;
_Atomic unsigned xehost_copies;

bool xehost_wanted(PFN_vkGetInstanceProcAddr gipa, VkInstance inst, VkPhysicalDevice pd)
{
    if (!xehost_requested()) return false;
    PFN_vkEnumerateDeviceExtensionProperties en = (PFN_vkEnumerateDeviceExtensionProperties)gipa(inst, "vkEnumerateDeviceExtensionProperties");
    uint32_t n = 0; bool ok = false;
    if (!en || en(pd, NULL, &n, NULL) != VK_SUCCESS || !n) return false;
    VkExtensionProperties *p = calloc(n, sizeof *p);
    if (p && en(pd, NULL, &n, p) >= 0) for (uint32_t i = 0; i < n; i++) if (!strcmp(p[i].extensionName, "VK_EXT_external_memory_host")) ok = true;
    free(p);
    return ok;
}

void xehost_open(XeHost *h, PFN_vkGetInstanceProcAddr gipa, VkInstance inst, VkPhysicalDevice pd, VkDevice dev)
{
    memset(h, 0, sizeof *h); h->dev = dev;
    PFN_vkGetDeviceProcAddr g = (PFN_vkGetDeviceProcAddr)gipa(inst, "vkGetDeviceProcAddr");
    PFN_vkGetPhysicalDeviceProperties2 pp = (PFN_vkGetPhysicalDeviceProperties2)gipa(inst, "vkGetPhysicalDeviceProperties2");
    PFN_vkGetPhysicalDeviceMemoryProperties mp = (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(inst, "vkGetPhysicalDeviceMemoryProperties");
    if (!g || !pp || !mp) return;
#define F(f) h->f = (PFN_vk##f)g(dev, "vk" #f)
    F(CreateBuffer); F(DestroyBuffer); F(AllocateMemory); F(FreeMemory); F(BindBufferMemory); F(GetBufferMemoryRequirements);
#undef F
    h->HostProps = (PFN_vkGetMemoryHostPointerPropertiesEXT)g(dev, "vkGetMemoryHostPointerPropertiesEXT");
    VkPhysicalDeviceExternalMemoryHostPropertiesEXT hp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &hp }; pp(pd, &p2);
    VkPhysicalDeviceMemoryProperties m; mp(pd, &m);
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < m.memoryTypeCount; i++) if ((m.memoryTypes[i].propertyFlags & want) == want) h->hostTypes |= 1u << i;
    h->align = hp.minImportedHostPointerAlignment;
    h->on = h->CreateBuffer && h->DestroyBuffer && h->AllocateMemory && h->FreeMemory && h->BindBufferMemory && h->GetBufferMemoryRequirements &&
            h->HostProps && h->hostTypes && h->align && !(h->align & (h->align - 1)) && h->align <= 65536;
}

static void drop(XeHost *h, int i)
{
    if (h->e[i].buf) h->DestroyBuffer(h->dev, h->e[i].buf, NULL);
    if (h->e[i].mem) h->FreeMemory(h->dev, h->e[i].mem, NULL);
    if (h->e[i].surf) {
        h->cachedBytes-=h->e[i].charge;
        CFRelease(h->e[i].surf);
    }
    memset(&h->e[i], 0, sizeof h->e[i]);
}
void xehost_close(XeHost *h)
{
    const bool report=h->dev && getenv("XEVT_LOG")!=NULL;
    size_t capacity=0;
    unsigned entries=0;
    if (h->dev) for (int i=0;i<XEHOST_MAX;i++) {
        if (report && h->e[i].surf) {
            capacity+=IOSurfaceGetAllocSize((IOSurfaceRef)h->e[i].surf);
            ++entries;
        }
        drop(h,i);
    }
    if (entries)
        fprintf(stderr,"xehost: released %u cached imports, %zu IOSurface bytes\n",entries,capacity);
    memset(h,0,sizeof *h);
}

static bool same_surface(const void *held, const void *current)
{
    if (held == current) return true;
    // Mach can deliver a different wrapper for the same IOSurface. The
    // entry holds a reference until drop(), so its ID cannot be recycled.
    const IOSurfaceID id = IOSurfaceGetID((IOSurfaceRef)current);
    return id && IOSurfaceGetID((IOSurfaceRef)held) == id;
}

// Serialized by the decoder between completed transfers. Sample at most
// once per second of active decoding. Avoid an observer calling into an
// unloaded dylib or releasing a buffer still in use by the transfer queue.
// XNU kern_memorystatus_notify.c reports dispatch levels on macOS.
static void update_pressure(XeHost *h)
{
    uint64_t now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    if (now<h->nextPressureNs) return;
    h->nextPressureNs=now+1000000000ull;
    uint32_t level;
    size_t length=sizeof level;
    if (!sysctlbyname("kern.memorystatus_vm_pressure_level",&level,&length,NULL,0) &&
        length==sizeof level && (level==DISPATCH_MEMORYPRESSURE_NORMAL ||
        level==DISPATCH_MEMORYPRESSURE_WARN || level==DISPATCH_MEMORYPRESSURE_CRITICAL))
        h->pressure=level;
}

static VkBuffer import(XeHost *h, uint8_t *base, size_t size, size_t capacity)
{
    update_pressure(h);
    int s=-1, hit=-1, live=0;
    for (int i = 0; i < XEHOST_MAX; i++) {
        if (!h->e[i].surf) { s=i; continue; }
        live++;
        // A host import belongs to an exact virtual range. Even equal IDs
        // cannot justify reusing a buffer mapped at a different address.
        if (h->e[i].base == base && h->e[i].size == size && h->e[i].charge == capacity &&
            same_surface(h->e[i].surf, xehost_surface)) hit=i;
    }
    VkMemoryHostPointerPropertiesEXT hp = { VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT };
    const VkExternalMemoryHandleTypeFlagBits ht = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    if (hit<0 && (h->HostProps(h->dev, ht, base, &hp) != VK_SUCCESS ||
                  !(hp.memoryTypeBits & h->hostTypes))) return VK_NULL_HANDLE;
    // Trim on hits as well as misses. Retain the current direct output
    // even if that surface alone exceeds the reduced budget.
    int entries=XEHOST_MAX;
    size_t bytes=XEHOST_BYTES;
    if (h->pressure==DISPATCH_MEMORYPRESSURE_WARN) {
        entries=XEHOST_MAX/4;
        bytes=XEHOST_BYTES/4;
    } else if (h->pressure==DISPATCH_MEMORYPRESSURE_CRITICAL) {
        entries=1;
    }
    if (bytes<capacity) bytes=capacity;
    const size_t added=hit<0 ? capacity : 0;
    while (live+(hit<0)>entries || h->cachedBytes>bytes-added) {
        int oldest=-1;
        for (int i=0;i<XEHOST_MAX;i++)
            if (i!=hit && h->e[i].surf && (oldest<0 || h->e[i].used<h->e[oldest].used)) oldest=i;
        if (oldest<0) return VK_NULL_HANDLE;
        drop(h,oldest);
        live--;
        s=oldest;
    }
    if (hit>=0) {
        h->e[hit].used=++h->tick;
        return h->e[hit].buf;
    }
    if (s<0) return VK_NULL_HANDLE;
    VkExternalMemoryBufferCreateInfo eb = { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, NULL, ht };
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &eb, 0, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
    if (h->CreateBuffer(h->dev, &bi, NULL, &h->e[s].buf) != VK_SUCCESS) { h->e[s].buf = VK_NULL_HANDLE; return VK_NULL_HANDLE; }
    VkMemoryRequirements r; h->GetBufferMemoryRequirements(h->dev, h->e[s].buf, &r);
    const uint32_t t = r.memoryTypeBits & hp.memoryTypeBits & h->hostTypes;
    VkImportMemoryHostPointerInfoEXT ip = { VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT, NULL, ht, base };
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ip, size, t ? (uint32_t)__builtin_ctz(t) : 0 };
    if (!t || r.size > size || h->AllocateMemory(h->dev, &ai, NULL, &h->e[s].mem) != VK_SUCCESS) { h->e[s].mem = VK_NULL_HANDLE; drop(h, s); return VK_NULL_HANDLE; }
    if (h->BindBufferMemory(h->dev, h->e[s].buf, h->e[s].mem, 0) != VK_SUCCESS) { drop(h, s); return VK_NULL_HANDLE; }
    h->e[s].surf = CFRetain(xehost_surface); h->e[s].base = base; h->e[s].size = size; h->e[s].used = ++h->tick;
    h->e[s].charge=capacity;
    h->cachedBytes+=capacity;
    return h->e[s].buf;
}

VkBuffer xehost_target(XeHost *h, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride, unsigned x0, unsigned y0,
                       unsigned w, unsigned hgt, unsigned bps, VkBufferImageCopy c[2])
{
    if (!h || !h->on || !xehost_surface || !y || !uv || !c || !w || !hgt || (bps!=1 && bps!=2) ||
        ((x0 | y0) & 1u) || x0>INT32_MAX || y0>INT32_MAX || w>INT32_MAX-x0 || hgt>INT32_MAX-y0 ||
        !h->align || (h->align & (h->align-1))) return VK_NULL_HANDLE;
    const unsigned cw = (w + 1) / 2, ch = (hgt + 1) / 2;
    const size_t ybytes=(size_t)w*bps, uvbytes=(size_t)cw*2*bps;
    if (ystride % bps || uvstride % (2*bps) || ystride < ybytes || uvstride < uvbytes ||
        ystride/bps > UINT32_MAX || uvstride/(2*bps) > UINT32_MAX) return VK_NULL_HANDLE;

    // The host import covers aligned pages, including any padding after the last UV row.
    // Keep both ends in this IOSurface. A layout we cannot import uses the staging path.
    // https://docs.vulkan.org/refpages/latest/refpages/source/VkImportMemoryHostPointerInfoEXT.html
    IOSurfaceRef surface=(IOSurfaceRef)xehost_surface;
    const uintptr_t addr=(uintptr_t)IOSurfaceGetBaseAddress(surface), ya=(uintptr_t)y, ua=(uintptr_t)uv;
    const size_t capacity=IOSurfaceGetAllocSize(surface), mask=(size_t)h->align-1;
    const uintptr_t start=ya & ~(uintptr_t)mask;
    if (!addr || capacity>XEHOST_BYTES || start<addr || ua<ya || ua-ya>((size_t)1<<28) || ((ya-start)|(ua-start))%4 ||
        capacity>UINTPTR_MAX-addr || ua-addr>capacity) return VK_NULL_HANDLE;
    const size_t split=ua-ya, remaining=capacity-(ua-addr);
    if (split<ybytes || hgt-1>(split-ybytes)/ystride ||
        remaining<uvbytes || ch-1>(remaining-uvbytes)/uvstride) return VK_NULL_HANDLE;
    const size_t end=ua-start+uvstride*(ch-1)+uvbytes;
    if (end>SIZE_MAX-mask) return VK_NULL_HANDLE;
    const size_t size=(end+mask)&~mask;
    if (size>capacity-(start-addr)) return VK_NULL_HANDLE;
    uint8_t *base=(uint8_t *)start;
    VkBuffer b = import(h, base, size, capacity);
    if (!b) { if (++h->refused >= 8 && !h->direct) h->on = false; return VK_NULL_HANDLE; }
    h->direct++;
    c[0] = (VkBufferImageCopy){ (VkDeviceSize)(ya-start), (uint32_t)(ystride / bps), 0, { VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 },
        { (int32_t)x0, (int32_t)y0, 0 }, { w, hgt, 1 } };
    c[1] = (VkBufferImageCopy){ (VkDeviceSize)(ua-start), (uint32_t)(uvstride / (2 * bps)), 0, { VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 },
        { (int32_t)(x0 / 2), (int32_t)(y0 / 2), 0 }, { cw, ch, 1 } };
    return b;
}
