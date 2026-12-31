// SPDX-License-Identifier: BSD-2-Clause
// Exercise the production import cache with real CoreVideo planes and ANV.
// Hold each distinct Mach wrapper until the run ends to exclude pointer reuse.
#include "video/src/xehost.h"
#import <Foundation/Foundation.h>
#include <CoreVideo/CoreVideo.h>
#include <IOSurface/IOSurface.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(2); } } while (0)
#define VK(x) CHECK((x) == VK_SUCCESS)
#define LOAD(f) PFN_vk##f f=(PFN_vk##f)get(instance,"vk" #f); CHECK(f)

// Reserve extra rows for page rounding. Also check that the GPU never
// overwrites them while filling the visible plane.
enum { Width = 640, Height = 384, Extra = 16, Guard = 0xa5, Frames = 12 };

static CVPixelBufferRef pixels(unsigned bps)
{
    CVPixelBufferRef pb = NULL;
    NSDictionary *attrs=@{(__bridge id)kCVPixelBufferIOSurfacePropertiesKey:@{}};
    OSType fmt=bps==1 ? kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange :
                        kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange;
    CHECK(CVPixelBufferCreate(NULL,Width,Height+Extra,fmt,(__bridge CFDictionaryRef)attrs,&pb)==kCVReturnSuccess && pb);
    return pb;
}

static void fill(PFN_vkGetInstanceProcAddr get, VkInstance instance, VkDevice device, VkQueue queue,
                 VkCommandBuffer cb, VkFence fence, VkBuffer buf, VkBufferImageCopy regions[2],
                 size_t bytes, unsigned bps, unsigned i, uint32_t pattern[2])
{
    LOAD(BeginCommandBuffer);
    LOAD(CmdFillBuffer);
    LOAD(CmdPipelineBarrier);
    LOAD(EndCommandBuffer);
    LOAD(QueueSubmit);
    LOAD(WaitForFences);
    LOAD(ResetFences);
    LOAD(ResetCommandBuffer);
    VkCommandBufferBeginInfo begin={VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VK(BeginCommandBuffer(cb,&begin));
    for (unsigned p=0;p<2;++p) {
        const uint32_t value=11+7*i+91*p;
        pattern[p]=bps==1 ? value*0x01010101u : (value<<6)*0x00010001u;
        CmdFillBuffer(cb,buf,regions[p].bufferOffset,bytes*(Height>>p),pattern[p]);
    }
    VkMemoryBarrier barrier={VK_STRUCTURE_TYPE_MEMORY_BARRIER,NULL,
        VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT};
    CmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,NULL,0,NULL);
    VK(EndCommandBuffer(cb));
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cb};
    VK(QueueSubmit(queue,1,&submit,fence));
    VK(WaitForFences(device,1,&fence,VK_TRUE,5000000000ull));
    VK(ResetFences(device,1,&fence));
    VK(ResetCommandBuffer(cb,0));
}

// Only the observation is injected. Allocate real two-plane surfaces and
// finish each transfer before the decoder advances to its next picture.
static void pressure(PFN_vkGetInstanceProcAddr get, VkInstance instance, VkPhysicalDevice gpu,
                     VkDevice device, VkQueue queue, VkCommandBuffer cb, VkFence fence, unsigned bps)
{
    enum { Pool = 24 };
    CVPixelBufferRef pool[Pool];
    uint32_t expected[Pool][2];
    XeHost host;
    xehost_open(&host,get,instance,gpu,device);
    CHECK(host.on);
    host.nextPressureNs=UINT64_MAX;
    size_t width=Width*bps, capacity=0;
    for (unsigned i=0;i<Pool;i++) {
        pool[i]=pixels(bps);
        IOSurfaceRef s=CVPixelBufferGetIOSurface(pool[i]);
        CHECK(s && !IOSurfaceLock(s,0,NULL));
        if (!i) capacity=IOSurfaceGetAllocSize(s);
        CHECK(capacity && IOSurfaceGetAllocSize(s)==capacity);
        for (unsigned p=0;p<2;p++) {
            CHECK(IOSurfaceGetBytesPerRowOfPlane(s,p)==width);
            memset(IOSurfaceGetBaseAddressOfPlane(s,p),Guard,width*((Height+Extra)>>p));
        }
        CHECK(!IOSurfaceUnlock(s,0,NULL));
    }
    unsigned peak=0;
    for (unsigned i=0;i<2*Pool+3;i++) {
        unsigned idx=i<Pool ? i : i==Pool ? 0 : i==Pool+1 ? 22 : i==Pool+2 ? 11 : i-(Pool+3);
        host.pressure=i<Pool ? DISPATCH_MEMORYPRESSURE_NORMAL : i==Pool ? DISPATCH_MEMORYPRESSURE_WARN :
                      i<=Pool+2 ? DISPATCH_MEMORYPRESSURE_CRITICAL : DISPATCH_MEMORYPRESSURE_NORMAL;
        IOSurfaceRef s=CVPixelBufferGetIOSurface(pool[idx]);
        VkBufferImageCopy regions[2];
        xehost_surface=s;
        VkBuffer buf=xehost_target(&host,IOSurfaceGetBaseAddressOfPlane(s,0),width,
            IOSurfaceGetBaseAddressOfPlane(s,1),width,0,0,Width,Height,bps,regions);
        xehost_surface=NULL;
        CHECK(buf);
        fill(get,instance,device,queue,cb,fence,buf,regions,width,bps,i%Frames,expected[idx]);
        unsigned count=0;
        for (int j=0;j<XEHOST_MAX;++j) count+=host.e[j].surf!=NULL;
        if (i==Pool-1 || i==2*Pool+2) CHECK(count==Pool);
        if (i==Pool) CHECK(count==6);
        if (i==Pool+1 || i==Pool+2) CHECK(count==1);
        CHECK(host.cachedBytes==capacity*count);
        if (count>peak) peak=count;
    }
    CHECK(host.direct==2*Pool+3 && !host.refused);
    xehost_close(&host);
    CHECK(!host.cachedBytes);
    for (unsigned i=0;i<Pool;i++) {
        IOSurfaceRef s=CVPixelBufferGetIOSurface(pool[i]);
        CHECK(!IOSurfaceLock(s,kIOSurfaceLockReadOnly,NULL));
        for (unsigned p=0;p<2;p++) {
            const uint32_t *data=IOSurfaceGetBaseAddressOfPlane(s,p);
            const size_t end=width*(Height>>p)/4;
            for (size_t x=0;x<end;x++) CHECK(data[x]==expected[i][p]);
            for (size_t x=end;x<end+width*(Extra>>p)/4;x++) CHECK(data[x]==Guard*0x01010101u);
        }
        CHECK(!IOSurfaceUnlock(s,kIOSurfaceLockReadOnly,NULL));
        CFRelease(pool[i]);
    }
    printf("injected levels format=%s direct=%u entries=%u/6/1/24 residual=0 guards=0\n",
           bps==1 ? "420v" : "x420",2*Pool+3,peak);
}

static unsigned exercise(PFN_vkGetInstanceProcAddr get, VkInstance instance, VkPhysicalDevice gpu,
                         VkDevice device, VkQueue queue, VkCommandBuffer cb, VkFence fence, unsigned bps)
{
    CVPixelBufferRef pb=pixels(bps);
    IOSurfaceRef parent=CVPixelBufferGetIOSurface(pb), refs[Frames];
    CHECK(parent && IOSurfaceGetPlaneCount(parent)==2);
    CHECK(IOSurfaceLock(parent,0,NULL)==0);
    for (unsigned p=0;p<2;++p) {
        CHECK(IOSurfaceGetHeightOfPlane(parent,p)==(size_t)((Height+Extra)>>p));
        CHECK(IOSurfaceGetBytesPerRowOfPlane(parent,p)==Width*bps);
        memset(IOSurfaceGetBaseAddressOfPlane(parent,p),Guard,Width*bps*((Height+Extra)>>p));
    }
    CHECK(IOSurfaceUnlock(parent,0,NULL)==0);
    mach_port_t port=IOSurfaceCreateMachPort(parent);
    CHECK(MACH_PORT_VALID(port));
    XeHost host;
    xehost_open(&host,get,instance,gpu,device);
    CHECK(host.on);
    VkBuffer first=VK_NULL_HANDLE;
    unsigned different=0, wrong=0, guards=0;
    const size_t bytes=Width*bps;
    for (unsigned i=0;i<Frames;++i) {
        IOSurfaceRef s=refs[i]=IOSurfaceLookupFromMachPort(port);
        CHECK(s && s!=parent && IOSurfaceGetID(s)==IOSurfaceGetID(parent));
        for (unsigned j=0;j<i;j++) CHECK(s!=refs[j]);
        CHECK(IOSurfaceGetBaseAddress(s)==IOSurfaceGetBaseAddress(parent));
        for (unsigned p=0;p<2;++p) {
            CHECK(IOSurfaceGetBaseAddressOfPlane(s,p)==IOSurfaceGetBaseAddressOfPlane(parent,p));
            CHECK(IOSurfaceGetBytesPerRowOfPlane(s,p)==bytes);
        }
        VkBufferImageCopy regions[2];
        xehost_surface=s;
        VkBuffer buf=xehost_target(&host,IOSurfaceGetBaseAddressOfPlane(s,0),bytes,
            IOSurfaceGetBaseAddressOfPlane(s,1),bytes,0,0,Width,Height,bps,regions);
        xehost_surface=NULL;
        CHECK(buf);
        if (!i) first=buf;
        if (buf!=first) ++different;
        uint32_t pattern[2];
        fill(get,instance,device,queue,cb,fence,buf,regions,bytes,bps,i,pattern);
        CHECK(IOSurfaceLock(parent,kIOSurfaceLockReadOnly,NULL)==0);
        for (unsigned p=0;p<2;++p) {
            const uint32_t *data=IOSurfaceGetBaseAddressOfPlane(parent,p);
            const size_t words=bytes*(Height>>p)/4;
            for (size_t x=0;x<words;++x) wrong+=data[x]!=pattern[p];
            for (size_t x=words;x<words+bytes*(Extra>>p)/4;++x) guards+=data[x]!=Guard*0x01010101u;
        }
        CHECK(IOSurfaceUnlock(parent,kIOSurfaceLockReadOnly,NULL)==0);
    }
    unsigned entries=0;
    for (int i=0;i<XEHOST_MAX;++i) entries+=host.e[i].surf!=NULL;
    const size_t capacity=IOSurfaceGetAllocSize(parent);
    printf("format=%s frames=%u entries=%u charged=%zu capacity=%zu changed=%u bytes=%zu wrong_words=%u guards=%u\n",
           bps==1 ? "420v" : "x420",Frames,entries,host.cachedBytes,capacity,different,
           bytes*Height*3/2*Frames,wrong,guards);
    unsigned failed=entries!=1 || host.cachedBytes!=capacity || different || wrong || guards ||
                    host.direct!=Frames || host.refused;
    for (unsigned i=0;i<Frames;++i) CFRelease(refs[i]);
    mach_port_deallocate(mach_task_self(),port);
    CFRelease(pb);
    xehost_close(&host);
    CHECK(!host.cachedBytes);
    return failed;
}

static int run(void)
{
    CHECK(NSProcessInfo.processInfo.thermalState<NSProcessInfoThermalStateSerious);
    int stage=0;
    size_t len=sizeof stage;
    CHECK(geteuid()!=0 && !sysctlbyname("debug.xegfx_stage",&stage,&len,NULL,0) && stage==7);
    void *icd=dlopen("/Library/GPUBundles/nvmtl-xe/libvulkan_intel.dylib",RTLD_NOW|RTLD_LOCAL);
    CHECK(icd);
    PFN_vkGetInstanceProcAddr get=(PFN_vkGetInstanceProcAddr)dlsym(icd,"vk_icdGetInstanceProcAddr");
    CHECK(get);
    VkInstance instance=VK_NULL_HANDLE;
    LOAD(CreateInstance);
    VkApplicationInfo app={VK_STRUCTURE_TYPE_APPLICATION_INFO,NULL,"XeHostTest",1,NULL,0,VK_API_VERSION_1_3};
    VkInstanceCreateInfo ci={VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,NULL,0,&app};
    VK(CreateInstance(&ci,NULL,&instance));
    LOAD(DestroyInstance);
    LOAD(EnumeratePhysicalDevices);
    LOAD(GetPhysicalDeviceProperties);
    LOAD(GetPhysicalDeviceQueueFamilyProperties);
    LOAD(CreateDevice);
    uint32_t n=1;
    VkPhysicalDevice gpu;
    VK(EnumeratePhysicalDevices(instance,&n,&gpu));
    CHECK(n==1);
    VkPhysicalDeviceProperties props;
    GetPhysicalDeviceProperties(gpu,&props);
    CHECK(props.vendorID==0x8086);
    CHECK(setenv("XEVIDEO_DIRECT","1",1)==0 && xehost_wanted(get,instance,gpu));
    VkQueueFamilyProperties queues[32];
    n=32;
    GetPhysicalDeviceQueueFamilyProperties(gpu,&n,queues);
    uint32_t family=0;
    while (family<n && !(queues[family].queueFlags&VK_QUEUE_GRAPHICS_BIT)) family++;
    CHECK(family<n);
    printf("pci=%04x:%04x queue=%u\n",props.vendorID,props.deviceID,family);
    const float priority=0.5f;
    VkDeviceQueueCreateInfo qi={VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,NULL,0,family,1,&priority};
    const char *ext=VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME;
    VkDeviceCreateInfo di={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,
        .pQueueCreateInfos=&qi,.enabledExtensionCount=1,.ppEnabledExtensionNames=&ext};
    VkDevice device;
    VK(CreateDevice(gpu,&di,NULL,&device));
    LOAD(DestroyDevice);
    LOAD(GetDeviceQueue);
    LOAD(CreateCommandPool);
    LOAD(DestroyCommandPool);
    LOAD(AllocateCommandBuffers);
    LOAD(CreateFence);
    LOAD(DestroyFence);
    VkQueue queue;
    GetDeviceQueue(device,family,0,&queue);
    VkCommandPoolCreateInfo pi={VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,NULL,
                                VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,family};
    VkCommandPool pool;
    VK(CreateCommandPool(device,&pi,NULL,&pool));
    VkCommandBufferAllocateInfo alloc={VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,NULL,
                                      pool,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
    VkCommandBuffer cb;
    VK(AllocateCommandBuffers(device,&alloc,&cb));
    VkFenceCreateInfo fi={VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    VK(CreateFence(device,&fi,NULL,&fence));
    unsigned failed=0;
    for (unsigned bps=1;bps<=2;++bps)
        failed+=exercise(get,instance,gpu,device,queue,cb,fence,bps);
    for (unsigned bps=1;bps<=2;++bps) pressure(get,instance,gpu,device,queue,cb,fence,bps);
    DestroyFence(device,fence,NULL);
    DestroyCommandPool(device,pool,NULL);
    DestroyDevice(device,NULL);
    DestroyInstance(instance,NULL);
    return failed ? 1 : 0;
}

int main(void)
{
    @autoreleasepool { return run(); }
}
