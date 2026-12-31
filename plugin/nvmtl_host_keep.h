/*
 * NullMoth NVIDIA driver for macOS
 * Copyright (c) 2026 NullMoth Systems.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#pragma once

// Short-lived strong references for the IOSurface wrapper cache. Included
// after NVMTLTexture, the environment policy and the logging declarations.
#define NVMTL_HKEEP_MAX   24
#define NVMTL_HKEEP_NS    1500000000ull
#define NVMTL_HKEEP_BYTES (256ull << 20)
static os_unfair_lock g_hkeep_lock = OS_UNFAIR_LOCK_INIT;
static NSMutableArray *g_hkeep;            // NVMTLTexture, least recently wrapped first
static uint64_t g_hkeep_bytes, g_hkeep_wraps, g_hkeep_found, g_hkeep_dropped;
static int g_hkeep_timer, g_hkeep_n;   // g_hkeep_n: g_hkeep.count, readable without the lock
// One process-wide listener for this process-wide keep. As recommended in
// dispatch/source.h, adjust future use only. The handler takes no locks,
// walks no textures and never calls Vulkan. The usual timer ages old entries.
static unsigned long g_hkeep_pressure;
static void nvmtl_hkeep_observe(void)
{
    static dispatch_once_t once;
    static dispatch_source_t source;
    dispatch_once(&once, ^{
        const unsigned long levels = DISPATCH_MEMORYPRESSURE_NORMAL |
                                     DISPATCH_MEMORYPRESSURE_WARN |
                                     DISPATCH_MEMORYPRESSURE_CRITICAL;
        source = dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0, levels,
                                        dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
        if (!source) return;  // Keep the existing hard limits and expiry.
        dispatch_source_set_event_handler(source, ^{
            unsigned long state = dispatch_source_get_data(source) & levels;
            if (state) __atomic_store_n(&g_hkeep_pressure, state, __ATOMIC_RELAXED);
        });
        dispatch_activate(source);
    });
}

static NSMutableArray *nvmtl_hkeep_touch(NVMTLTexture *t);
static void nvmtl_hkeep_arm(void)
{
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)NVMTL_HKEEP_NS), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSMutableArray *drop = nvmtl_hkeep_touch(nil);   // arms again while anything is kept
        (void)drop;                                       // released here, outside the lock
    });
}
// t: a texture laid over its surface's pages that was just made or wrapped again (nil: only expire). Returns what left the
// keep, for the caller to release once it holds no lock (a texture's dealloc destroys Vulkan objects).
static NSMutableArray *nvmtl_hkeep_touch(NVMTLTexture *t)
{
    static int env;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        const char *e = getenv("NVMTL_HOST_KEEP"); env = !e ? 2 : e[0] == '1';
    });
    const BOOL on = env == 2 ? nvmtl_xe_on() : env;
    if (t && !on && !__atomic_load_n(&g_hkeep_n, __ATOMIC_ACQUIRE)) return nil;
    if (t && on) nvmtl_hkeep_observe();
    NSMutableArray *out = nil; BOOL arm = NO; uint64_t wraps = 0;
    os_unfair_lock_lock(&g_hkeep_lock);
    // Order expiry with touches. Sampling before taking the lock can make
    // a new entry look billions of seconds old in the unsigned subtraction.
    const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    if (!t) g_hkeep_timer = 0;
    const unsigned long pressure = __atomic_load_n(&g_hkeep_pressure, __ATOMIC_RELAXED);
    if (t && on && !(pressure & DISPATCH_MEMORYPRESSURE_CRITICAL)) {
        const NSUInteger i = g_hkeep ? [g_hkeep indexOfObjectIdenticalTo:t] : NSNotFound;
        const BOOL hit = i != NSNotFound;
        const uint64_t bytes = hit ? t->_hkeepBytes : (t->_surf ? IOSurfaceGetAllocSize(t->_surf) : 0);
        // An oversized import must not evict everything just to evict itself.
        // At warning level admit or renew only within a quarter of the budget.
        // Do not evict older entries to make room under this softer limit.
        BOOL admit = bytes && bytes <= NVMTL_HKEEP_BYTES;
        if (admit && (pressure & DISPATCH_MEMORYPRESSURE_WARN))
            admit = g_hkeep.count + (hit ? 0 : 1) <= NVMTL_HKEEP_MAX/4 &&
                    g_hkeep_bytes + (hit ? 0 : bytes) <= NVMTL_HKEEP_BYTES/4;
        if (admit) {
            if (hit) {
                [g_hkeep removeObjectAtIndex:i];
                ++g_hkeep_found;
            } else {
                if (!g_hkeep) g_hkeep = [NSMutableArray new];
                t->_hkeepBytes = bytes;
                g_hkeep_bytes += bytes;
            }
            t->_hkeepAt = now;
            [g_hkeep addObject:t];
            wraps = ++g_hkeep_wraps;
        }
    }
    while (g_hkeep.count) {   // oldest first: off, too old, too many or too large
        NVMTLTexture *o = g_hkeep[0];
        if (on && g_hkeep.count <= NVMTL_HKEEP_MAX && g_hkeep_bytes <= NVMTL_HKEEP_BYTES && now - o->_hkeepAt < NVMTL_HKEEP_NS) break;
        if (!out) out = [NSMutableArray new];
        [out addObject:o]; g_hkeep_bytes -= o->_hkeepBytes; [g_hkeep removeObjectAtIndex:0]; g_hkeep_dropped++;
    }
    __atomic_store_n(&g_hkeep_n, (int)g_hkeep.count, __ATOMIC_RELEASE);
    if (g_hkeep.count && !g_hkeep_timer) { g_hkeep_timer = 1; arm = YES; }
    const unsigned long held = (unsigned long)g_hkeep.count; const uint64_t found = g_hkeep_found, dropped = g_hkeep_dropped, mb = g_hkeep_bytes >> 20;
    os_unfair_lock_unlock(&g_hkeep_lock);
    if (arm) nvmtl_hkeep_arm();
    if (wraps && (wraps == 1 || (wraps & 4095) == 0))   // a timer pass (t nil) counts no wrap and says nothing
        nvlog_every("host keep: %llu wraps of a surface over its own pages, %llu found kept (no new import), %llu let go, %lu held now (%llu MB)",
                  (unsigned long long)wraps, (unsigned long long)found, (unsigned long long)dropped, held, (unsigned long long)mb);
    return out;
}
