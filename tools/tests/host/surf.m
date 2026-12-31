// SPDX-License-Identifier: BSD-2-Clause
// Substitutions are limited to IOSurface, the kernel transport and GPU work.
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <IOSurface/IOSurface.h>
#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>

static unsigned copies;
// The GPU and kernel transport are deterministic test doubles. The final
// write, row stride, padding and CPU readback use a real macOS IOSurface.
static BOOL writeSurface(IOSurfaceRef target,uint32_t colour) {
    if (!target) return YES;
    if (IOSurfaceLock(target,0,NULL)!=kIOReturnSuccess) return NO;
    uint8_t *bytes=IOSurfaceGetBaseAddress(target);
    const size_t pitch=IOSurfaceGetBytesPerRow(target);
    for (unsigned y=0;y<48;++y) {
        uint32_t *row=(uint32_t *)(bytes+y*pitch);
        for (unsigned x=0;x<63;++x) row[x]=colour+(y<<8)+x;
    }
    ++copies;
    return IOSurfaceUnlock(target,0,NULL)==kIOReturnSuccess;
}
static unsigned mismatch(IOSurfaceRef target,uint32_t colour) {
    assert(IOSurfaceLock(target,kIOSurfaceLockReadOnly,NULL)==kIOReturnSuccess);
    const uint8_t *bytes=IOSurfaceGetBaseAddress(target);
    const size_t pitch=IOSurfaceGetBytesPerRow(target);
    unsigned diff=0;
    for (unsigned y=0;y<48;++y) {
        const uint32_t *row=(const uint32_t *)(bytes+y*pitch);
        for (unsigned x=0;x<63;++x) diff+=row[x]!=colour+(y<<8)+x;
        for (size_t i=252;i<pitch;++i) diff+=bytes[y*pitch+i]!=0xd3;
    }
    assert(IOSurfaceUnlock(target,kIOSurfaceLockReadOnly,NULL)==kIOReturnSuccess);
    return diff;
}

@interface NVMTLTexture : NSObject {
@public uint32_t _surf, _plane; BOOL _vramOn; unsigned published;
    IOSurfaceRef target; uint32_t colour;
}
- (BOOL)nvmtlSurfaceOut;
- (BOOL)nvmtlSurfaceOutDirtied:(BOOL)dirty;
@end
@implementation NVMTLTexture
- (BOOL)nvmtlSurfaceOut { ++published; return writeSurface(target,colour); }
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
#define IOSurfaceGetID mockSurfaceID
static uint32_t mockSurfaceID(uint32_t s) { return s; }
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
static NVMTLCommandBuffer *twoParts(NVMTLTexture *t) {
    NVMTLCommandBuffer *cb=[NVMTLCommandBuffer new];
    NVMTLSubmissionPart *one=[NVMTLSubmissionPart new], *two=[NVMTLSubmissionPart new];
    one->surfaces=@[t];
    two->surfaces=@[t];
    cb->_parts=@[one,two];
    nvmtl_ws_mark_pending(cb);
    return cb;
}
static int twoQueues(void) {
    NSDictionary *config=@{(__bridge id)kIOSurfaceWidth:@63,(__bridge id)kIOSurfaceHeight:@48,
                           (__bridge id)kIOSurfaceBytesPerElement:@4,(__bridge id)kIOSurfaceBytesPerRow:@320,
                           (__bridge id)kIOSurfacePixelFormat:@(0x42475241)};
    IOSurfaceRef mem=IOSurfaceCreate((__bridge CFDictionaryRef)config);
    assert(mem && IOSurfaceGetBytesPerRow(mem)>=320);
    assert(IOSurfaceLock(mem,0,NULL)==kIOReturnSuccess);
    memset(IOSurfaceGetBaseAddress(mem),0xd3,48*IOSurfaceGetBytesPerRow(mem));
    assert(IOSurfaceUnlock(mem,0,NULL)==kIOReturnSuccess);
    // Deterministic transport ID 9 represents a real surface. The second
    // producer has only finished the first of its two submission parts.
    NVMTLTexture *valid=texture(9), *aborted=texture(9), *next=texture(9);
    valid->_vramOn=aborted->_vramOn=next->_vramOn=NO;
    valid->target=aborted->target=next->target=mem;
    valid->colour=0xff110000; aborted->colour=0xff220000; next->colour=0xff330000;
    NVMTLCommandBuffer *q1=make(@[valid]), *q2=twoParts(aborted);
    land(q1);
    assert(!copies && !releases[9]);
    NSMutableArray *batch=[NSMutableArray new];
    assert(!nvmtl_ws_part_landed(q2,0,batch).count && !batch.count && !copies);
    nvmtl_ws_mark_ready(q2); // submission failed before its final part
    nvmtl_ws_mark_ready(q2);
    const unsigned wrong=mismatch(mem,valid->colour), firstCopies=copies;
    // Deliver a late callback while the transport ID is in use again.
    NVMTLCommandBuffer *q3=make(@[next]);
    for (NVMTLTexture *t in nvmtl_ws_part_landed(q2,1,batch)) assert([t nvmtlSurfaceOut]);
    assert(nvmtl_ws_publish_settled(batch,q2));
    const unsigned stale=mismatch(mem,valid->colour);
    land(q3);
    const unsigned end=mismatch(mem,next->colour);
    CFRelease(mem);
    if (wrong || stale || end || firstCopies!=1 || copies!=2 || aborted->published ||
        marks[9]!=3 || releases[9]!=2 || nvmtl_ws_pending_holds.count ||
        nvmtl_ws_deferred.count || nvmtl_ws_kernel_marks.count) {
        fprintf(stderr,"FAIL two queues, cancelled partial writer and reused ID: pixel mismatches %u/%u/%u, copies %u/%u\n",
                wrong,stale,end,firstCopies,copies);
        return 1;
    }
    puts("PASS two queues, cancelled partial writer and reused ID: 9072 CPU pixels checked, padding intact, two copies");
    return 0;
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
    if (twoQueues()) return 1;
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
