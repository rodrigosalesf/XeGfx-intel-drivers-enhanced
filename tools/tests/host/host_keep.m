// SPDX-License-Identifier: BSD-2-Clause
// The production keep, with byte charges in place of surfaces, a controlled
// uptime and synthetic dispatch events. No VM stress or GPU allocations.
#import <Foundation/Foundation.h>
#include <os/lock.h>
#include <stdlib.h>

static int failures;
#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr,"line %d failed: %s\n",__LINE__,#test); ++failures; } } while (0)

@interface NVMTLTexture : NSObject {
@public
    uint64_t _surf, _hkeepAt, _hkeepBytes;
}
@end

static uint64_t ticks = 1;
static BOOL enabled = YES, unavailable;
static dispatch_block_t timer;
static dispatch_source_t simulated;
static dispatch_semaphore_t handled;
static unsigned observers;

static BOOL nvmtl_xe_on(void) { return enabled; }
static void nvlog_every(const char *message, ...) { (void)message; }

static __attribute__((unused)) dispatch_source_t
makeSource(dispatch_source_type_t kind, uintptr_t handle, unsigned long mask, dispatch_queue_t queue)
{
    CHECK(kind == DISPATCH_SOURCE_TYPE_MEMORYPRESSURE && !handle && queue);
    CHECK(mask == (DISPATCH_MEMORYPRESSURE_NORMAL | DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL));
    ++observers;
    if (unavailable) return nil;
    simulated = dispatch_source_create(DISPATCH_SOURCE_TYPE_DATA_REPLACE, 0, 0, queue);
    return simulated;
}

static __attribute__((unused)) void setHandler(dispatch_source_t source, dispatch_block_t handler)
{
    dispatch_source_set_event_handler(source, ^{
        handler();
        dispatch_semaphore_signal(handled);
    });
}

#define dispatch_source_create makeSource
#define dispatch_source_set_event_handler setHandler
#define dispatch_after(when, queue, block) do { CHECK(!timer); timer = (block); } while (0)
#define clock_gettime_nsec_np(clock) ticks
#define IOSurfaceGetAllocSize(surface) (surface)
#include "nvmtl_host_keep.h"
#undef dispatch_source_create
#undef dispatch_source_set_event_handler
#undef dispatch_after
#undef clock_gettime_nsec_np
#undef IOSurfaceGetAllocSize

@implementation NVMTLTexture
- (void)dealloc { os_unfair_lock_assert_not_owner(&g_hkeep_lock); }
@end

static NVMTLTexture *texture(uint64_t bytes)
{
    NVMTLTexture *t = [NVMTLTexture new];
    t->_surf = bytes;
    return t;
}

static void expire(void)
{
    dispatch_block_t action = timer;
    CHECK(action);
    timer = nil;
    if (action) action();
}

static void signalLevel(unsigned long level)
{
    if (!simulated) return;
    dispatch_source_merge_data(simulated, level);
    CHECK(!dispatch_semaphore_wait(handled, dispatch_time(DISPATCH_TIME_NOW, 2*NSEC_PER_SEC)));
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        unavailable = argc == 2 && !strcmp(argv[1], "--unavailable");
        unsetenv("NVMTL_HOST_KEEP");
        handled = dispatch_semaphore_create(0);
        const uint64_t mb = 1ULL<<20;
        enabled = NO;
        nvmtl_hkeep_touch(texture(mb));
        CHECK(!timer && !g_hkeep.count && !observers);
        enabled = YES;
        NVMTLTexture *hot = texture(4*mb);
        nvmtl_hkeep_touch(hot);
        ++ticks;
        nvmtl_hkeep_touch(texture(256*mb+1));
        CHECK(g_hkeep.count==1 && g_hkeep.firstObject==hot && g_hkeep_bytes==4*mb);
        nvmtl_hkeep_touch(texture(0));
        CHECK(g_hkeep.count==1 && g_hkeep_bytes==4*mb);
        nvmtl_hkeep_touch(texture(252*mb));
        CHECK(g_hkeep.count==2 && g_hkeep_bytes==256*mb);
        nvmtl_hkeep_touch(hot);
        nvmtl_hkeep_touch(texture(mb));
        CHECK(g_hkeep.firstObject==hot && g_hkeep.count==2 && g_hkeep_bytes==5*mb);
        if (unavailable) {
            CHECK(observers==1 && !simulated);
            ticks += 1500000000;
            expire();
            CHECK(!g_hkeep.count && !g_hkeep_bytes && !timer);
            printf("host keep: unavailable observer, %d failures\n", failures);
            return failures != 0;
        }
        CHECK(observers==1 && simulated);
        if (!simulated) return 1;

        // A pending timer is the only path needed to drain a quiet client.
        signalLevel(DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL);
        nvmtl_hkeep_touch(texture(mb));
        CHECK(g_hkeep.count==2 && g_hkeep_bytes==5*mb);
        signalLevel(DISPATCH_MEMORYPRESSURE_CRITICAL);
        CHECK(g_hkeep.count==2 && g_hkeep_bytes==5*mb);
        const uint64_t age = hot->_hkeepAt;
        ticks += 500000000;
        nvmtl_hkeep_touch(hot);
        nvmtl_hkeep_touch(texture(mb));
        CHECK(hot->_hkeepAt==age && g_hkeep.count==2 && g_hkeep_bytes==5*mb);
        ticks = age + 1500000000;
        expire();
        CHECK(!g_hkeep.count && !g_hkeep_bytes && !timer);
        nvmtl_hkeep_touch(texture(mb));
        CHECK(!timer && !g_hkeep.count);

        signalLevel(DISPATCH_MEMORYPRESSURE_WARN);
        nvmtl_hkeep_touch(texture(64*mb+1));
        CHECK(!timer && !g_hkeep.count);
        nvmtl_hkeep_touch(hot);
        for (int i=0; i<5; ++i) nvmtl_hkeep_touch(texture(12*mb));
        CHECK(g_hkeep.count==6 && g_hkeep_bytes==64*mb);
        ++ticks;
        nvmtl_hkeep_touch(hot);
        nvmtl_hkeep_touch(texture(mb));
        CHECK(g_hkeep.count==6 && g_hkeep_bytes==64*mb && g_hkeep.lastObject==hot);
        CHECK(hot->_hkeepAt==ticks);
        ticks += 1500000000;
        expire();
        CHECK(!timer && !g_hkeep_bytes);

        for (int i=0; i<8; ++i) nvmtl_hkeep_touch(texture(mb));
        CHECK(g_hkeep.count==6 && g_hkeep_bytes==6*mb);
        signalLevel(DISPATCH_MEMORYPRESSURE_NORMAL);
        nvmtl_hkeep_touch(hot);
        nvmtl_hkeep_touch(texture(80*mb));
        CHECK(g_hkeep.count==8 && g_hkeep_bytes==90*mb);
        signalLevel(DISPATCH_MEMORYPRESSURE_WARN);
        ++ticks;
        nvmtl_hkeep_touch(hot);
        nvmtl_hkeep_touch(texture(mb));
        CHECK(hot->_hkeepAt<ticks && g_hkeep.count==8 && g_hkeep_bytes==90*mb);
        ticks += 1500000000;
        expire();
        CHECK(!timer && !g_hkeep_bytes);

        signalLevel(DISPATCH_MEMORYPRESSURE_NORMAL);
        nvmtl_hkeep_touch(hot);
        dispatch_apply(1024, dispatch_get_global_queue(QOS_CLASS_UTILITY,0), ^(size_t i) {
            @autoreleasepool {
                nvmtl_hkeep_touch((i%2) ? texture(mb) : hot);
            }
        });
        CHECK(g_hkeep.count==24 && g_hkeep_bytes>=24*mb && g_hkeep_bytes<=27*mb);
        CHECK(observers==1);
        enabled = NO;
        nvmtl_hkeep_touch(hot);
        CHECK(!g_hkeep.count && !g_hkeep_bytes);
        expire();
        CHECK(!timer);
        dispatch_source_cancel(simulated);
        printf("host keep: size, recency, pressure, expiry, 1024 concurrent touches, %d failures\n",failures);
    }
    return failures != 0;
}
