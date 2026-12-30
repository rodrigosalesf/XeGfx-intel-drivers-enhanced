// SPDX-License-Identifier: BSD-2-Clause
// Substitutions are limited to IOSurface, the kernel transport and GPU work.
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>

@interface NVMTLTexture : NSObject {
@public uint32_t _surf, _plane; BOOL _vramOn; unsigned published;
}
- (BOOL)nvmtlSurfaceOut;
- (BOOL)nvmtlSurfaceOutDirtied:(BOOL)dirty;
@end
@implementation NVMTLTexture
- (BOOL)nvmtlSurfaceOut { ++published; return YES; }
- (BOOL)nvmtlSurfaceOutDirtied:(BOOL)dirty { assert(dirty); ++published; return YES; }
@end
@interface NVMTLSubmissionPart : NSObject { @public NSArray *surfaces; } @end
@implementation NVMTLSubmissionPart @end
@interface NVMTLCommandBuffer : NSObject {
@public unsigned completed, scheduled; NSArray *_parts; unsigned _wsHandoff; NSCondition *_completionCondition; BOOL _completionReady;
}
- (void)commit;
- (void)waitUntilCompleted;
- (void)waitUntilScheduled;
@property(readonly) int status;
- (BOOL)commitAndWaitUntilSubmitted;
@end
static const int MTLCommandBufferStatusError = 5;
static BOOL enabled = YES;
static unsigned marks[16], releases[16], refused;
static uint32_t IOSurfaceGetID(uint32_t s) { return s; }
static BOOL nvmtl_ws_kernel_waits(void) { return enabled; }
static int nvmtl_vk_accel_surface_wait(void) { return 1; }
static int nvmtl_vk_surface_dirty(uint32_t s, uint32_t p) { assert(s && !p); return 0; }
static int nvmtl_vk_surface_gpu_mark(uint32_t s, int pending) {
    assert(s < 16 && s);
    if (!pending) { ++releases[s]; return 0; }
    ++marks[s];
    return refused == s;
}
#define nvlog(...) ((void)0)
#include "marks.inc"
@implementation NVMTLCommandBuffer
- (void)commit {}
- (void)waitUntilCompleted { ++completed; }
- (void)waitUntilScheduled { ++scheduled; }
- (int)status { return 0; }
#define getprogname() "WindowServer"
#include "present.inc"
#undef getprogname
@end
static NVMTLTexture *texture(unsigned idn) {
    NVMTLTexture *t = [NVMTLTexture new]; t->_surf = idn; t->_vramOn = YES; return t;
}
static NVMTLCommandBuffer *make(NSArray *items) {
    NVMTLCommandBuffer *cb = [NVMTLCommandBuffer new];
    NVMTLSubmissionPart *part = [NVMTLSubmissionPart new];
    part->surfaces = items;
    cb->_parts = @[part];
    cb->_completionCondition = [NSCondition new];
    nvmtl_ws_mark_pending(cb);
    return cb;
}
static void land(NVMTLCommandBuffer *cb) {
    NSMutableArray *settled = [NSMutableArray new];
    assert(!nvmtl_ws_part_landed(cb, 0, settled).count);
    assert(nvmtl_ws_publish_settled(settled, cb));
    nvmtl_ws_mark_ready(cb);
}
int main(void) { @autoreleasepool {
    enabled = NO;
    NVMTLCommandBuffer *off = make(@[texture(1)]);
    assert(!off->_wsHandoff && !marks[1]);
    assert([off commitAndWaitUntilSubmitted] && off->completed && !off->scheduled);
    enabled = YES;
    NVMTLTexture *a = texture(2), *b = texture(3), *c = texture(4);
    refused = 3;
    NVMTLCommandBuffer *older = make(@[a, a, b]);
    if (older->_wsHandoff != 2) {
        fprintf(stderr, "FAIL per-surface refusal bypassed local wait\n");
        return 1;
    }
    assert(marks[2] == 1 && marks[3] == 1);
    NVMTLCommandBuffer *newer = make(@[a, c]);
    assert(newer->_wsHandoff == 1 && marks[2] == 2 && marks[4] == 1);
    land(older);
    assert(!a->published && !releases[2] && b->published == 1 && !releases[3]);
    land(newer);
    assert(a->published == 1 && c->published == 1 && releases[2] == 1 && releases[4] == 1);
    assert(!nvmtl_ws_pending_holds.count && !nvmtl_ws_deferred.count);
    NVMTLCommandBuffer *failed = make(@[a,b]);
    nvmtl_ws_mark_ready(failed);
    nvmtl_ws_mark_ready(failed);
    assert(releases[2] == 2 && !releases[3]);
    puts("PASS mixed admission, last-holder publication, refusal and error cleanup");
    assert(!nvmtl_ws_kernel_marks.count);
    assert([newer commitAndWaitUntilSubmitted] && newer->scheduled && !newer->completed);
    assert(!nvmtl_ws_execution_ready(older, .001));
    assert(![older commitAndWaitUntilSubmitted] && !older->completed && !older->scheduled);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
        [older->_completionCondition lock];
        older->_completionReady = YES;
        [older->_completionCondition broadcast];
        [older->_completionCondition unlock];
    });
    assert(nvmtl_ws_execution_ready(older, 2));
    assert(nvmtl_ws_execution_ready(older, 0));
    assert([older commitAndWaitUntilSubmitted] && !older->scheduled && !older->completed);
    puts("PASS bounded execution wait and completion wakeup");
    return 0;
} }
