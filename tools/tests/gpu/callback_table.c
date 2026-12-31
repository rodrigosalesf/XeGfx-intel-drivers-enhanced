// SPDX-License-Identifier: BSD-2-Clause
// Execute the translated AIR array_ref<void> fixture through the XeGfx ICD.
// Every address, including decoy slots, refers to the same private allocation.
#define VK_NO_PROTOTYPES 1
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include "callback_spv.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failed: %s\n", #x); return 2; } } while (0)
#define RESOLVE(f) PFN_vk##f f = (PFN_vk##f)get(instance, "vk" #f); CHECK(f)
#define VK(f, ...) CHECK(f(__VA_ARGS__) == VK_SUCCESS)

enum { BYTES = 4096, TRIALS = 4 };

int main(void)
{
    int stage = 0;
    size_t size = sizeof stage;
    CHECK(geteuid() && !sysctlbyname("debug.xegfx_stage", &stage, &size, NULL, 0) && stage == 7);
    void *lib = dlopen("/Library/GPUBundles/nvmtl-xe/libvulkan_intel.dylib", RTLD_NOW | RTLD_LOCAL);
    CHECK(lib);
    PFN_vkGetInstanceProcAddr get = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vk_icdGetInstanceProcAddr");
    CHECK(get);
    VkInstance instance = VK_NULL_HANDLE;
    RESOLVE(CreateInstance);
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "XeGfxCallback", 1, NULL, 0, VK_API_VERSION_1_3};
    VkInstanceCreateInfo ci = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app};
    VK(CreateInstance, &ci, NULL, &instance);
    RESOLVE(DestroyInstance);
    RESOLVE(EnumeratePhysicalDevices);
    RESOLVE(GetPhysicalDeviceProperties);
    RESOLVE(GetPhysicalDeviceFeatures2);
    RESOLVE(GetPhysicalDeviceQueueFamilyProperties);
    RESOLVE(GetPhysicalDeviceMemoryProperties);
    RESOLVE(CreateDevice);
    RESOLVE(DestroyDevice);
    RESOLVE(GetDeviceQueue);
    uint32_t count = 1;
    VkPhysicalDevice gpu;
    VK(EnumeratePhysicalDevices, instance, &count, &gpu);
    CHECK(count == 1);
    VkPhysicalDeviceProperties props;
    GetPhysicalDeviceProperties(gpu, &props);
    CHECK(props.vendorID == 0x8086 && props.apiVersion >= VK_API_VERSION_1_3);
    VkPhysicalDeviceBufferDeviceAddressFeatures bda = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
    VkPhysicalDeviceFeatures2 query = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &bda};
    GetPhysicalDeviceFeatures2(gpu, &query);
    CHECK(bda.bufferDeviceAddress && query.features.shaderInt64);
    VkQueueFamilyProperties families[32];
    count = 32;
    GetPhysicalDeviceQueueFamilyProperties(gpu, &count, families);
    uint32_t family = 0;
    while (family < count && !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++family;
    CHECK(family < count);
    float priority = 1.0f;
    VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, family, 1, &priority};
    VkPhysicalDeviceFeatures features = {.shaderInt64 = VK_TRUE};
    VkPhysicalDeviceBufferDeviceAddressFeatures enable = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES, .bufferDeviceAddress = VK_TRUE};
    VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &enable, 0, 1, &qi, 0, NULL, 0, NULL, &features};
    VkDevice device;
    VK(CreateDevice, gpu, &di, NULL, &device);
    VkQueue queue;
    GetDeviceQueue(device, family, 0, &queue);
    CHECK(queue);

    RESOLVE(CreateBuffer);
    RESOLVE(DestroyBuffer);
    RESOLVE(GetBufferMemoryRequirements);
    RESOLVE(AllocateMemory);
    RESOLVE(FreeMemory);
    RESOLVE(BindBufferMemory);
    RESOLVE(GetBufferDeviceAddress);
    RESOLVE(MapMemory);
    RESOLVE(UnmapMemory);
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, BYTES,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VK_SHARING_MODE_EXCLUSIVE};
    VkBuffer buffer;
    VK(CreateBuffer, device, &bi, NULL, &buffer);
    VkMemoryRequirements req;
    GetBufferMemoryRequirements(device, buffer, &req);
    VkPhysicalDeviceMemoryProperties mem;
    GetPhysicalDeviceMemoryProperties(gpu, &mem);
    const VkMemoryPropertyFlags flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = 0;
    while (type < mem.memoryTypeCount && (!(req.memoryTypeBits & (1u << type)) ||
           (mem.memoryTypes[type].propertyFlags & flags) != flags)) ++type;
    CHECK(type < mem.memoryTypeCount);
    VkMemoryAllocateFlagsInfo addr = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, NULL, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &addr, req.size, type};
    VkDeviceMemory memory;
    VK(AllocateMemory, device, &ai, NULL, &memory);
    VK(BindBufferMemory, device, buffer, memory, 0);
    void *map;
    VK(MapMemory, device, memory, 0, BYTES, 0, &map);
    VkBufferDeviceAddressInfo info = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, buffer};
    VkDeviceAddress base = GetBufferDeviceAddress(device, &info);
    CHECK(base && !(base & 7) && base <= UINT64_MAX - BYTES);

    RESOLVE(CreateDescriptorSetLayout);
    RESOLVE(DestroyDescriptorSetLayout);
    RESOLVE(CreateDescriptorPool);
    RESOLVE(DestroyDescriptorPool);
    RESOLVE(AllocateDescriptorSets);
    RESOLVE(UpdateDescriptorSets);
    VkDescriptorSetLayoutBinding binding = {640, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &binding};
    VkDescriptorSetLayout layout;
    VK(CreateDescriptorSetLayout, device, &li, NULL, &layout);
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps};
    VkDescriptorPool pool;
    VK(CreateDescriptorPool, device, &pi, NULL, &pool);
    VkDescriptorSetAllocateInfo si = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, pool, 1, &layout};
    VkDescriptorSet set;
    VK(AllocateDescriptorSets, device, &si, &set);
    VkDescriptorBufferInfo db = {buffer, 0, BYTES};
    VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 640, 0, 1,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &db};
    UpdateDescriptorSets(device, 1, &write, 0, NULL);

    RESOLVE(CreatePipelineLayout);
    RESOLVE(DestroyPipelineLayout);
    RESOLVE(CreateShaderModule);
    RESOLVE(DestroyShaderModule);
    RESOLVE(CreateComputePipelines);
    RESOLVE(DestroyPipeline);
    VkPipelineLayoutCreateInfo pli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &layout};
    VkPipelineLayout pl;
    VK(CreatePipelineLayout, device, &pli, NULL, &pl);
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof shader, shader};
    VkShaderModule module;
    VK(CreateShaderModule, device, &mi, NULL, &module);
    // The fixture has a single non-atomic store. Dispatch exactly one invocation.
    const uint32_t dims[] = {1, 1, 1};
    const VkSpecializationMapEntry entries[] = {{0, 0, 4}, {1, 4, 4}, {2, 8, 4}};
    VkSpecializationInfo spec = {3, entries, sizeof dims, dims};
    VkComputePipelineCreateInfo compute = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0,
                  VK_SHADER_STAGE_COMPUTE_BIT, module, "main", &spec}, .layout = pl};
    VkPipeline pipeline;
    VK(CreateComputePipelines, device, VK_NULL_HANDLE, 1, &compute, NULL, &pipeline);
    DestroyShaderModule(device, module, NULL);

    RESOLVE(CreateCommandPool);
    RESOLVE(DestroyCommandPool);
    RESOLVE(AllocateCommandBuffers);
    RESOLVE(BeginCommandBuffer);
    RESOLVE(CmdBindPipeline);
    RESOLVE(CmdBindDescriptorSets);
    RESOLVE(CmdPipelineBarrier);
    RESOLVE(CmdDispatch);
    RESOLVE(EndCommandBuffer);
    RESOLVE(CreateFence);
    RESOLVE(DestroyFence);
    RESOLVE(ResetFences);
    RESOLVE(QueueSubmit);
    RESOLVE(WaitForFences);
    VkCommandPoolCreateInfo cpi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, 0, family};
    VkCommandPool cp;
    VK(CreateCommandPool, device, &cpi, NULL, &cp);
    VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, cp,
                                        VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer cb;
    VK(AllocateCommandBuffers, device, &cai, &cb);
    VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VK(BeginCommandBuffer, cb, &begin);
    VkMemoryBarrier toGPU = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_HOST_WRITE_BIT,
                              VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
    CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                       0, 1, &toGPU, 0, NULL, 0, NULL);
    CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
    CmdDispatch(cb, 1, 1, 1);
    VkMemoryBarrier toCPU = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                       0, 1, &toCPU, 0, NULL, 0, NULL);
    VK(EndCommandBuffer, cb);
    VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence done;
    VK(CreateFence, device, &fi, NULL, &done);
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
    const unsigned tables[TRIALS] = {64, 76, 131, 172};
    const unsigned targets[TRIALS] = {1760, 2004, 2400, 3124};
    for (unsigned t = 0; t < TRIALS; ++t) {
        uint64_t *slots = map;
        for (unsigned i = 0; i < BYTES / 8; ++i) slots[i] = base + 3200 + 8 * ((i + t) % 64);
        slots[32] = base; // snapshot of the table itself (nvmtl_address_snapshot)
        slots[0] = base + 8 * tables[t];
        slots[tables[t] + 1] = base + targets[t];
        uint8_t expected[BYTES];
        const uint32_t guard = 0xfeed0000u + t, seven = 7;
        memcpy((uint8_t *)map + targets[t], &guard, sizeof guard);
        memcpy(expected, map, BYTES);
        memcpy(expected + targets[t], &seven, sizeof seven);
        VK(ResetFences, device, 1, &done);
        VK(QueueSubmit, queue, 1, &submit, done);
        VK(WaitForFences, device, 1, &done, VK_TRUE, 5000000000ull);
        CHECK(memcmp(expected, map, BYTES) == 0);
    }
    DestroyFence(device, done, NULL);
    DestroyCommandPool(device, cp, NULL);
    DestroyPipeline(device, pipeline, NULL);
    DestroyPipelineLayout(device, pl, NULL);
    DestroyDescriptorPool(device, pool, NULL);
    DestroyDescriptorSetLayout(device, layout, NULL);
    UnmapMemory(device, memory);
    DestroyBuffer(device, buffer, NULL);
    FreeMemory(device, memory, NULL);
    DestroyDevice(device, NULL);
    DestroyInstance(instance, NULL);
    printf("Intel %04x:%04x\n", props.vendorID, props.deviceID);
    printf("PASS slot=1 value=7 trials=%d bytes_per_trial=%d unexpected=0\n", TRIALS, BYTES);
    return 0;
}
