// SPDX-License-Identifier: BSD-2-Clause
// Inspect the actual XeGfx ICD. Do not pick a different provider through a loader.
#define VK_NO_PROTOTYPES 1
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/sysctl.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"failed: %s\n",#x); return 2; } } while (0)
#define RESOLVE(f) PFN_vk##f f=(PFN_vk##f)get(instance,"vk" #f); CHECK(f)
#define EXT(s) has(extensions,count,"VK_" #s)
static int has(VkExtensionProperties *ext, uint32_t n, const char *name) {
    for (uint32_t i=0;i<n;++i) if (!strcmp(ext[i].extensionName,name)) return 1;
    return 0;
}

int main(void)
{
    int stage=0;
    size_t size=sizeof stage;
    CHECK(geteuid()!=0 && sysctlbyname("debug.xegfx_stage",&stage,&size,NULL,0)==0 && stage==7);
    void *lib=dlopen("/Library/GPUBundles/nvmtl-xe/libvulkan_intel.dylib",RTLD_NOW|RTLD_LOCAL);
    CHECK(lib);
    PFN_vkGetInstanceProcAddr get=(PFN_vkGetInstanceProcAddr)dlsym(lib,"vk_icdGetInstanceProcAddr");
    CHECK(get);
    VkInstance instance=VK_NULL_HANDLE;
    RESOLVE(CreateInstance);
    VkApplicationInfo app={VK_STRUCTURE_TYPE_APPLICATION_INFO,NULL,"XeGfxCaps",1,NULL,0,VK_API_VERSION_1_3};
    VkInstanceCreateInfo ci={VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,NULL,0,&app};
    CHECK(CreateInstance(&ci,NULL,&instance)==VK_SUCCESS);
    RESOLVE(DestroyInstance);
    RESOLVE(EnumeratePhysicalDevices);
    RESOLVE(GetPhysicalDeviceFeatures2);
    RESOLVE(GetPhysicalDeviceProperties2);
    RESOLVE(GetPhysicalDeviceQueueFamilyProperties);
    RESOLVE(GetPhysicalDeviceFormatProperties2);
    RESOLVE(EnumerateDeviceExtensionProperties);
    uint32_t n=1, count=0;
    VkPhysicalDevice gpu;
    CHECK(EnumeratePhysicalDevices(instance,&n,&gpu)==VK_SUCCESS && n==1);
    CHECK(EnumerateDeviceExtensionProperties(gpu,NULL,&count,NULL)==VK_SUCCESS && count);
    VkExtensionProperties *extensions=calloc(count,sizeof *extensions);
    CHECK(extensions && EnumerateDeviceExtensionProperties(gpu,NULL,&count,extensions)==VK_SUCCESS);
    VkPhysicalDeviceVulkan12Features f12={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan13Features f13={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,&f12};
    VkPhysicalDeviceFeatures2 f2={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,&f13};
    VkPhysicalDeviceMeshShaderFeaturesEXT mesh={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT};
    VkPhysicalDeviceDeviceGeneratedCommandsFeaturesEXT dgc={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEVICE_GENERATED_COMMANDS_FEATURES_EXT};
    if (EXT(EXT_mesh_shader)) { mesh.pNext=f2.pNext; f2.pNext=&mesh; }
    if (EXT(EXT_device_generated_commands)) { dgc.pNext=f2.pNext; f2.pNext=&dgc; }
    GetPhysicalDeviceFeatures2(gpu,&f2);
    VkPhysicalDeviceVulkan13Properties p13={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES};
    VkPhysicalDeviceVulkan12Properties p12={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES,&p13};
    VkPhysicalDeviceVulkan11Properties p11={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES,&p12};
    VkPhysicalDeviceProperties2 p2={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&p11};
    GetPhysicalDeviceProperties2(gpu,&p2);
    const VkPhysicalDeviceProperties p=p2.properties;
    CHECK(p.vendorID==0x8086);
    VkQueueFamilyProperties q[32]; n=32;
    GetPhysicalDeviceQueueFamilyProperties(gpu,&n,q);
    VkQueueFlags flags=0;
    for (uint32_t i=0;i<n;++i) flags|=q[i].queueFlags;
    printf("{\"pci\":\"%04x:%04x\",\"api\":\"%u.%u.%u\",\"driver\":%u,\"queueFlags\":%u",
        p.vendorID,p.deviceID,VK_API_VERSION_MAJOR(p.apiVersion),VK_API_VERSION_MINOR(p.apiVersion),
        VK_API_VERSION_PATCH(p.apiVersion),p.driverVersion,flags);
#define FIELD(k,v) printf(",\"" #k "\":%u",(uint32_t)(v))
    FIELD(meshExtension,EXT(EXT_mesh_shader)); FIELD(mesh,mesh.meshShader); FIELD(task,mesh.taskShader);
    FIELD(dgcEXT,EXT(EXT_device_generated_commands)); FIELD(dgc,dgc.deviceGeneratedCommands);
    FIELD(dgcNV,EXT(NV_device_generated_commands)); FIELD(dgcKHR,EXT(KHR_device_generated_commands));
    FIELD(tessellation,f2.features.tessellationShader);
    FIELD(indirectFirstInstance,f2.features.drawIndirectFirstInstance); FIELD(multiDrawIndirect,f2.features.multiDrawIndirect);
    FIELD(descriptorBuffer,EXT(EXT_descriptor_buffer)); FIELD(indexing,f12.descriptorIndexing);
    FIELD(nonuniformImages,f12.shaderSampledImageArrayNonUniformIndexing);
    FIELD(runtimeArrays,f12.runtimeDescriptorArray); FIELD(partiallyBound,f12.descriptorBindingPartiallyBound);
    FIELD(sampledImageLimit,p12.maxDescriptorSetUpdateAfterBindSampledImages);
    FIELD(storageImageLimit,p12.maxDescriptorSetUpdateAfterBindStorageImages);
    FIELD(timeline,f12.timelineSemaphore); FIELD(sync2,f13.synchronization2);
    FIELD(externalHost,EXT(EXT_external_memory_host)); FIELD(modifiers,EXT(EXT_image_drm_format_modifier));
    FIELD(sparseQueue,!!(flags&VK_QUEUE_SPARSE_BINDING_BIT)); FIELD(sparse,f2.features.sparseBinding);
    FIELD(sparseBuffer,f2.features.sparseResidencyBuffer); FIELD(sparseImage,f2.features.sparseResidencyImage2D);
    FIELD(formatlessRead,f2.features.shaderStorageImageReadWithoutFormat);
    FIELD(formatlessWrite,f2.features.shaderStorageImageWriteWithoutFormat);
    FIELD(atomic64Buffer,f12.shaderBufferInt64Atomics); FIELD(atomic64Shared,f12.shaderSharedInt64Atomics);
    FIELD(subgroup,p11.subgroupSize); FIELD(subgroupMin,p13.minSubgroupSize); FIELD(subgroupMax,p13.maxSubgroupSize);
    FIELD(subgroupStages,p11.subgroupSupportedStages); FIELD(subgroupOperations,p11.subgroupSupportedOperations);
    FIELD(simdSizeControl,f13.subgroupSizeControl); FIELD(subgroupRequiredStages,p13.requiredSubgroupSizeStages);
    const VkFormat formats[]={VK_FORMAT_B8G8R8A8_UNORM,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_R32_UINT,VK_FORMAT_R32_SINT};
    for (unsigned i=0;i<4;i++) {
        VkFormatProperties3 features={VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
        VkFormatProperties2 props={VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,&features};
        GetPhysicalDeviceFormatProperties2(gpu,formats[i],&props);
        printf(",\"format_%u\":{\"linear\":%llu,\"optimal\":%llu,\"atomic\":%u,\"read\":%u,\"write\":%u}",
            formats[i],(unsigned long long)features.linearTilingFeatures,(unsigned long long)features.optimalTilingFeatures,
            !!(features.optimalTilingFeatures&VK_FORMAT_FEATURE_2_STORAGE_IMAGE_ATOMIC_BIT),
            !!(features.optimalTilingFeatures&VK_FORMAT_FEATURE_2_STORAGE_READ_WITHOUT_FORMAT_BIT),
            !!(features.optimalTilingFeatures&VK_FORMAT_FEATURE_2_STORAGE_WRITE_WITHOUT_FORMAT_BIT));
    }
    FIELD(decodeQueue,!!(flags&VK_QUEUE_VIDEO_DECODE_BIT_KHR)); FIELD(encodeQueue,!!(flags&VK_QUEUE_VIDEO_ENCODE_BIT_KHR));
    FIELD(av1,EXT(KHR_video_decode_av1)); FIELD(vp9,EXT(KHR_video_decode_vp9));
    FIELD(h264,EXT(KHR_video_decode_h264)); FIELD(hevc,EXT(KHR_video_decode_h265));
    FIELD(h264encode,EXT(KHR_video_encode_h264)); FIELD(hevcEncode,EXT(KHR_video_encode_h265));
    puts("}");
    free(extensions);
    DestroyInstance(instance,NULL);
    return 0;
}
