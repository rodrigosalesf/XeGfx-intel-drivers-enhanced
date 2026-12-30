// SPDX-License-Identifier: BSD-2-Clause
// The registry, commit and pin creation code is production code. Only GPU
// objects are replaced with countable host allocations. No MTLDevice is opened.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdatomic.h>
#include <assert.h>

@interface NVMTLResidencySet : NSObject <MTLResidencySet> {
@public id<MTLDevice> _dev; NSString *_label;
}
- (instancetype)initWithCapacity:(NSUInteger)n;
- (NSArray *)nvmtlCommittedAllocations;
@end
@interface NVMTLCommandQueue : NSObject { @public NSMutableArray *_resSets; } @end
@implementation NVMTLCommandQueue @end
@interface NVMTLCommandBuffer : NSObject {
@public NVMTLCommandQueue *_queue; NSMutableArray *_residencySets;
}
@end
@implementation NVMTLCommandBuffer @end
@interface NVMTLHeapMembers : NSObject { @public NSCondition *_cv; NSHashTable *_members; } @end
@implementation NVMTLHeapMembers @end
@interface Allocation : NSObject <MTLAllocation> { @public NSUInteger _size; } @end
@implementation Allocation
- (NSUInteger)allocatedSize { return _size; }
@end
@interface NVMTLHeap : Allocation { @public NVMTLHeapMembers *registry; } @end
@implementation NVMTLHeap @end
static NVMTLHeapMembers *nvmtl_heap_members(NVMTLHeap *heap) { return heap->registry; }
@interface NVMTLHeapPin : NSObject { @public NSArray *items; }
- (instancetype)initWithMembers:(NSArray *)objects;
@end
@implementation NVMTLHeapPin
- (instancetype)initWithMembers:(NSArray *)objects { if ((self = [super init])) items = objects; return self; }
@end
static NSMutableSet *nvmtl_identity_set(NSUInteger n) { return [NSMutableSet setWithCapacity:n]; }
#import "NVMTLResidency.m"

static void stress(void) {
    enum { count = 256, rounds = 8 };
    NVMTLResidencySet *r = [[NVMTLResidencySet alloc] initWithCapacity:NSUIntegerMax];
    NSMutableArray *items = [NSMutableArray new];
    for (NSUInteger i = 0; i < count; ++i) {
        Allocation *a = [Allocation new]; a->_size = 4096; [items addObject:a];
    }
    dispatch_queue_t q = dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0);
    for (unsigned k = 0; k < rounds; ++k) {
        dispatch_apply(count, q, ^(size_t i) { @autoreleasepool {
            Allocation *a = items[i];
            [r addAllocation:a]; [r addAllocation:a];
            if (!(i % 7)) [r commit];
            if (!(i % 5)) [r requestResidency];
            if (!(i % 3)) [r endResidency];
            assert([r containsAllocation:a] && r.allocationCount <= count);
            assert(r.allocatedSize % 4096 == 0);
            assert([r nvmtlCommittedAllocations].count <= count);
        }});
        [r commit];
        NSArray *before = r.allAllocations;
        assert([r nvmtlCommittedAllocations].count == count && r.allocatedSize == count * 4096);
        dispatch_apply(count, q, ^(size_t i) { @autoreleasepool {
            [r removeAllocation:items[i]];
            if (!(i % 13)) [r commit];
            assert(![r containsAllocation:items[i]]);
        }});
        [r commit];
        assert(!r.allocatedSize && !r.allocationCount && before.count == count);
    }
    [r endResidency];
    puts("PASS concurrent add, remove, commit, request, end and immutable reads");
}

static void lifetime(void) {
    NVMTLResidencySet *s = [[NVMTLResidencySet alloc] initWithCapacity:0];
    __attribute__((objc_precise_lifetime)) NVMTLCommandBuffer *cb = [NVMTLCommandBuffer new];
    cb->_queue = [NVMTLCommandQueue new];
    cb->_queue->_resSets = [NSMutableArray arrayWithObject:s];
    cb->_residencySets = [NSMutableArray arrayWithObject:s];
    __weak Allocation *member;
    __attribute__((objc_precise_lifetime)) NVMTLHeapPin *flight;
    @autoreleasepool {
        NVMTLHeap *h = [NVMTLHeap new]; h->_size = NSUIntegerMax;
        h->registry = [NVMTLHeapMembers new]; h->registry->_cv = [NSCondition new];
        h->registry->_members = [NSHashTable weakObjectsHashTable];
        __attribute__((objc_precise_lifetime)) Allocation *b = [Allocation new];
        member = b; [h->registry->_members addObject:b];
        Allocation *a = [Allocation new]; a->_size = 1;
        id<MTLAllocation> list[] = {a, h, a};
        [s addAllocations:list count:3]; [s commit];
        assert(s.allocatedSize == UINT64_MAX && s.allocationCount == 2);
        [s requestResidency];
    }
    @autoreleasepool {
        assert(member);
        flight = nvmtl_command_residency(cb);
        assert(flight && flight->items.count == 3 && !cb->_residencySets);
        [s endResidency]; [s removeAllAllocations]; [s commit];
        assert(member && !s.allocatedSize && !nvmtl_command_residency(cb));
    }
    // Releasing the pin also destroys a weak heap registry. Foundation
    // may autorelease a member during teardown depending on array order.
    // Drain that work while the set and command buffer are still live.
    @autoreleasepool { flight = nil; }
    assert(!member);
}

int main(void) { @autoreleasepool {
    stress();
    for (int i = 0; i < 64; ++i) @autoreleasepool { lifetime(); }
    puts("PASS 64x request, de-duplication, byte saturation, heap pin and final release");
    return 0;
} }
