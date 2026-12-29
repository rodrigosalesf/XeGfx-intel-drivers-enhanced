// SPDX-License-Identifier: BSD-2-Clause
// Included in nvmtl_vk.c after dispatch initialization. The archive owns its
// Vulkan cache. Nothing from a different archive is exported by this code.
// https://docs.vulkan.org/refpages/latest/refpages/source/VkPipelineCacheHeaderVersionOne.html
#pragma once
#define XE_ARCHIVE_CACHE_LIMIT (64u * 1024u * 1024u)
_Static_assert(sizeof(VkPipelineCacheHeaderVersionOne)==32, "Vulkan v1 header on x86_64");
static _Atomic uint64_t xe_archive_loads, xe_archive_creations, xe_archive_modules;

__attribute__((visibility("default")))
int xe_archive_stats_v1(uint64_t *out, size_t n)
{
    if (!out || n<3) return -1;
    out[0]=atomic_load_explicit(&xe_archive_modules,memory_order_relaxed);
    out[1]=atomic_load_explicit(&xe_archive_loads,memory_order_relaxed);
    out[2]=atomic_load_explicit(&xe_archive_creations,memory_order_relaxed);
    if (n>3) out[3]=atomic_load_explicit(&xe_feedback_valid,memory_order_relaxed);
    if (n>4) out[4]=atomic_load_explicit(&xe_feedback_hits,memory_order_relaxed);
    return 0;
}

void *xe_cache_new(const void *bytes, size_t length, uint32_t *driver)
{
    if (length>XE_ARCHIVE_CACHE_LIMIT || (!!bytes != !!length) || nvmtl_vk_init()) return NULL;
    VkPhysicalDeviceProperties pp;
    pvkGetPhysicalDeviceProperties(g_pdev,&pp);
    if (length) {
        VkPipelineCacheHeaderVersionOne head;
        if (length<sizeof head || *driver!=pp.driverVersion) return NULL;
        memcpy(&head,bytes,sizeof head);
        if (head.headerSize!=sizeof head || head.headerVersion!=VK_PIPELINE_CACHE_HEADER_VERSION_ONE ||
            head.vendorID!=pp.vendorID || head.deviceID!=pp.deviceID ||
            memcmp(head.pipelineCacheUUID,pp.pipelineCacheUUID,VK_UUID_SIZE)) return NULL;
    }
    *driver=pp.driverVersion;
    // Without EXTERNALLY_SYNCHRONIZED, concurrent builds may share this cache.
    VkPipelineCacheCreateInfo ci={VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,NULL,0,length,bytes};
    VkPipelineCache handle=VK_NULL_HANDLE;
    if (pvkCreatePipelineCache(g_dev,&ci,NULL,&handle)!=VK_SUCCESS) return NULL;
    if (length) atomic_fetch_add_explicit(&xe_archive_loads,1,memory_order_relaxed);
    return (void *)handle;
}

void xe_cache_destroy(void *cache)
{
    if (cache) pvkDestroyPipelineCache(g_dev,(VkPipelineCache)cache,NULL);
}

void *xe_cache_copy(void *cache, size_t *length)
{
    if (!cache) return NULL;
    // A concurrent build can grow the cache between the size query and the
    // actual read. Never persist partial bytes reported with VK_INCOMPLETE.
    for (int i=0; i<3; ++i) {
        size_t n=0;
        if (pvkGetPipelineCacheData(g_dev,(VkPipelineCache)cache,&n,NULL)!=VK_SUCCESS ||
            n<sizeof(VkPipelineCacheHeaderVersionOne) || n>XE_ARCHIVE_CACHE_LIMIT) return NULL;
        void *data=malloc(n);
        if (!data) return NULL;
        VkResult r=pvkGetPipelineCacheData(g_dev,(VkPipelineCache)cache,&n,data);
        if (r==VK_SUCCESS) { *length=n; return data; }
        free(data);
        if (r!=VK_INCOMPLETE) break;
    }
    return NULL;
}

void xe_cache_consumed(size_t count)
{
    atomic_fetch_add_explicit(&xe_archive_modules,count,memory_order_relaxed);
}
