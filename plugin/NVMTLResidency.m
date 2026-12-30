/*
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Included after the heap and resource pin implementations in NVMTLObjects.m.
 */

// Capture heap membership at submission. The heap's registry is weak, so
// keeping the heap alone cannot keep an indirect binding alive.
static NVMTLHeapPin *nvmtl_residency_pin(NSArray *allocations) {
    if (!allocations.count) return nil;
    NSMutableSet *items = nvmtl_identity_set(allocations.count);
    for (id a in allocations) {
        [items addObject:a];
        if (![a isKindOfClass:[NVMTLHeap class]]) continue;
        NVMTLHeapMembers *m = nvmtl_heap_members(a);
        [m->_cv lock];
        NSArray *members = m->_members.allObjects;
        [m->_cv unlock];
        [items addObjectsFromArray:members];
    }
    return [[NVMTLHeapPin alloc] initWithMembers:items.allObjects];
}

@interface NVMTLResidencySet () {
    NSMutableSet *_pending;
    NSArray *_committed;
    uint64_t _bytes;
    NSObject *_publication;
    NVMTLHeapPin *_requestedPin;
    BOOL _requested, _dirty;
}
@end

@implementation NVMTLResidencySet
- (instancetype)initWithCapacity:(NSUInteger)n {
    if ((self = [super init])) {
        _pending = nvmtl_identity_set(MIN(n, 4096u));
        _publication = [NSObject new];
        _committed = @[];
    }
    return self;
}
- (id<MTLDevice>)device { return _dev; }
- (NSString *)label { return _label; }
- (uint64_t)allocatedSize { @synchronized (_publication) { return _bytes; } }
- (NSArray *)nvmtlCommittedAllocations { @synchronized (_publication) { return _committed; } }
- (BOOL)containsAllocation:(id<MTLAllocation>)a {
    @synchronized (_pending) { return a && [_pending containsObject:a]; }
}
- (NSArray<id<MTLAllocation>> *)allAllocations { @synchronized (_pending) { return _pending.allObjects; } }
- (NSUInteger)allocationCount { @synchronized (_pending) { return _pending.count; } }
- (void)addAllocation:(id<MTLAllocation>)a {
    if (!a) return;
    @synchronized (_pending) { if (![_pending containsObject:a]) { [_pending addObject:a]; _dirty = YES; } }
}
- (void)addAllocations:(const id<MTLAllocation> __unsafe_unretained [])a count:(NSUInteger)n {
    if (!a) return;
    @synchronized (_pending) {
        NSUInteger before = _pending.count;
        for (NSUInteger i = 0; i < n; i++) if (a[i]) [_pending addObject:a[i]];
        if (_pending.count != before) _dirty = YES;
    }
}
- (void)removeAllocation:(id<MTLAllocation>)a {
    if (!a) return;
    @synchronized (_pending) { if ([_pending containsObject:a]) { [_pending removeObject:a]; _dirty = YES; } }
}
- (void)removeAllocations:(const id<MTLAllocation> __unsafe_unretained [])a count:(NSUInteger)n {
    if (!a) return;
    @synchronized (_pending) {
        NSUInteger before = _pending.count;
        for (NSUInteger i = 0; i < n; i++) if (a[i]) [_pending removeObject:a[i]];
        if (_pending.count != before) _dirty = YES;
    }
}
- (void)removeAllAllocations {
    // Releasing the last buffer can invoke the client's bytesNoCopy deallocator.
    __attribute__((objc_precise_lifetime)) NSArray *old;
    @synchronized (_pending) {
        if (!_pending.count) return;
        old = _pending.allObjects;
        [_pending removeAllObjects];
        _dirty = YES;
    }
    (void)old;
}
- (void)commit {
    __attribute__((objc_precise_lifetime)) NSArray *old;
    __attribute__((objc_precise_lifetime)) NVMTLHeapPin *previous;
    @synchronized (_publication) {
        NSArray *next;
        @synchronized (_pending) {
            if (!_dirty) return;
            next = _pending.allObjects;
            _dirty = NO;
        }
        uint64_t bytes = 0;
        for (id<MTLAllocation> a in next) {
            uint64_t size = a.allocatedSize;
            bytes = size > UINT64_MAX - bytes ? UINT64_MAX : bytes + size;
        }
        old = _committed;
        previous = _requestedPin;
        _requestedPin = _requested ? nvmtl_residency_pin(next) : nil;
        _committed = next;
        _bytes = bytes;
    }
    (void)old; (void)previous;
}
- (void)requestResidency {
    @synchronized (_publication) {
        if (!_requested) _requestedPin = nvmtl_residency_pin(_committed);
        _requested = YES;
    }
}
- (void)endResidency {
    __attribute__((objc_precise_lifetime)) NVMTLHeapPin *previous;
    @synchronized (_publication) {
        previous = _requestedPin;
        _requestedPin = nil;
        _requested = NO;
    }
    (void)previous;
}
@end

// Registration, publication and GPU lifetime are separate. Do not walk
// heaps, wait for residency migration or release a client resource under
// either the registration lock or the command scheduler lock.
static NVMTLHeapPin *nvmtl_command_residency(NVMTLCommandBuffer *cb) {
    NSArray *queue, *local;
    @synchronized ([NVMTLResidencySet class]) {
        queue = [cb->_queue->_resSets copy];
        local = cb->_residencySets;
        cb->_residencySets = nil;
    }
    if (!queue.count && !local.count) return nil;
    NSMutableSet *sets = nvmtl_identity_set(queue.count + local.count);
    if (queue) [sets addObjectsFromArray:queue];
    if (local) [sets addObjectsFromArray:local];
    NSMutableArray *allocations = [NSMutableArray new];
    for (NVMTLResidencySet *s in sets) {
        if ([s isKindOfClass:[NVMTLResidencySet class]])
            [allocations addObjectsFromArray:[s nvmtlCommittedAllocations]];
        else
            [allocations addObject:s];  // unknown object keeps the full ANV memory list
    }
    return nvmtl_residency_pin(allocations);
}
