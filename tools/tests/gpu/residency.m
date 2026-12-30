// SPDX-License-Identifier: BSD-2-Clause
// Only the residency set refers to each probe. The shader never dereferences
// a probe, including on a driver that drops it before the GPU is finished.
#import "xe_provider.h"

typedef void (*ListCheck)(int, uint64_t *);
enum { N = 128, BYTES = N * sizeof(uint32_t) };
static id<MTLResidencySet> makeSet(id<MTLDevice> d) {
    MTLResidencySetDescriptor *desc = [MTLResidencySetDescriptor new];
    desc.label = @"submission resources";
    desc.initialCapacity = 4;
    return [d newResidencySetWithDescriptor:desc error:NULL];
}

static void membership(id<MTLDevice> d) {
    id<MTLResidencySet> s = makeSet(d);
    id<MTLBuffer> b = [d newBufferWithLength:4096 options:MTLResourceStorageModeShared];
    MTLHeapDescriptor *hd = [MTLHeapDescriptor new];
    hd.storageMode = MTLStorageModePrivate;
    hd.size = 4 * 1024 * 1024;
    id<MTLHeap> h = [d newHeapWithDescriptor:hd];
    check(s && s.device == d && [s.label isEqualToString:@"submission resources"] && b.allocatedSize &&
          h.allocatedSize, "real buffer, heap and residency set");
    if (!s || !b || !h) return;
    id<MTLAllocation> items[] = {b, h, b};
    [s addAllocations:items count:3];
    [s addAllocation:h];
    check(s.allocationCount == 2 && s.allAllocations.count == 2 && [s containsAllocation:b] &&
          [s containsAllocation:h], "pending membership counts unique allocations");
    check(!s.allocatedSize, "new allocations do not change committed bytes");
    [s requestResidency];
    [s commit];
    const uint64_t expected = b.allocatedSize + h.allocatedSize;
    check(s.allocatedSize == expected, "one committed byte count per allocation");
    NSArray *before = s.allAllocations;
    [s removeAllocations:items count:1];
    check(![s containsAllocation:b] && s.allocationCount == 1 && before.count == 2 &&
          s.allocatedSize == expected, "removal cannot change a previously returned snapshot or committed bytes");
    [s commit];
    check(s.allocatedSize == h.allocatedSize, "removal takes effect on commit");
    [s removeAllAllocations];
    check(!s.allocationCount && s.allocatedSize == h.allocatedSize, "remove-all remains staged");
    [s commit];
    [s endResidency];
    check(!s.allocatedSize && !s.allAllocations.count, "empty committed set");
}

// Test queue and command-buffer registration independently. Force each command
// to remain queued across removeAll + commit. A live set alone is insufficient.
static int lifetime(id<MTLDevice> d, id<MTLComputePipelineState> pipeline, BOOL modern, BOOL byQueue,
                    ListCheck stats, int mode) {
    id<MTLSharedEvent> gate = [d newSharedEvent], done = [d newSharedEvent];
    id<MTLBuffer> out = [d newBufferWithLength:BYTES options:MTLResourceStorageModeShared];
    id<MTLResidencySet> r = makeSet(d);
    id<MTLCommandQueue> q = modern ? nil : [d newCommandQueue];
    id<MTL4CommandQueue> q4 = modern ? [d newMTL4CommandQueue] : nil;
    id<MTL4CommandAllocator> alloc = modern ? [d newCommandAllocator] : nil;
    if (!r || !gate || !done || !out.contents || (modern ? !q4 || !alloc : !q))
        return problem("command setup", nil);
    uint64_t initial[4] = {0}, final[4] = {0};
    __weak id<MTLBuffer> probe;
    __weak id<MTLBuffer> member;
    @autoreleasepool {
        id<MTLBuffer> b = [d newBufferWithLength:16384 options:MTLResourceStorageModeShared];
        if (!b) return problem("probe allocation", nil);
        probe = b;
        [r addAllocation:b];
        // The heap registry is weak. The client owns the member until
        // submission, after which the queued snapshot owns it.
        __attribute__((objc_precise_lifetime)) id<MTLBuffer> placed = nil;
        if (modern) {
            MTLHeapDescriptor *hd = [MTLHeapDescriptor new];
            hd.size = 4 * 1024 * 1024;
            hd.storageMode = MTLStorageModePrivate;
            id<MTLHeap> h = [d newHeapWithDescriptor:hd];
            placed = [h newBufferWithLength:4096 options:MTLResourceStorageModePrivate];
            if (!placed) return problem("placed buffer allocation", nil);
            member = placed;
            [r addAllocation:h];
        }
        [r commit];
        if (modern) {
            id<MTL4CommandBuffer> cb = [d newCommandBuffer];
            if (!cb) return problem("MTL4 command buffer", nil);
            [cb beginCommandBufferWithAllocator:alloc];
            if (byQueue) [q4 addResidencySet:r]; else [cb useResidencySet:r];
            id<MTL4ComputeCommandEncoder> e = [cb computeCommandEncoder];
            [e fillBuffer:out range:NSMakeRange(0, BYTES) value:0x37];
            [e endEncoding];
            [cb endCommandBuffer];
            [q4 waitForEvent:gate value:1];
            [q4 commit:&cb count:1];
            [q4 signalEvent:done value:1];
            if (byQueue) [q4 removeResidencySet:r];
        } else {
            id<MTLCommandBuffer> cb = [q commandBuffer];
            if (!cb) return problem("MTL3 command buffer", nil);
            if (byQueue) [q addResidencySet:r]; else [cb useResidencySet:r];
            [cb encodeWaitForEvent:gate value:1];
            id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
            [e setComputePipelineState:pipeline];
            [e setBuffer:out offset:0 atIndex:0];
            [e dispatchThreadgroups:MTLSizeMake(N / 32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
            [e endEncoding];
            [cb encodeSignalEvent:done value:1];
            [cb commit];
            if (byQueue) [q removeResidencySet:r];
        }
        [r removeAllAllocations];
        [r commit];
    }
    printf("Metal %d %s\n", modern ? 4 : 3, byQueue ? "queue" : "command buffer");
    @autoreleasepool {
        check(probe != nil && !done.signaledValue,
              "queued work retains the old committed buffer");
        if (modern) check(member != nil, "queued work retains heap members present at submission");
    }
    if (stats && mode) stats(mode == 2, initial);
    gate.signaledValue = 1;
    if (![done waitUntilSignaledValue:1 timeoutMS:4000]) return problem("residency event timeout", nil);
    if (stats && mode) stats(mode == 2, final);
    BOOL correct = YES;
    for (unsigned i = 0; i < N; ++i) {
        if (((const uint32_t *)out.contents)[i] != (modern ? 0x37373737u : i * 13u + 73u)) correct = NO;
    }
    check(correct, "GPU result survived set replacement");
    if (mode && !modern) {
        printf("ANV mode %d submitted %llu, omitted %llu, unnamed %llu/%llu\n", mode,
               final[0]-initial[0], final[1]-initial[1], final[2]-initial[2], final[3]-initial[3]);
        check(stats && final[0] > initial[0] && final[2] == initial[2] && final[3] == initial[3],
              "ANV received a list with no unlisted references or bindings");
    }
    BOOL released = NO;
    for (unsigned retry = 0; retry < 200 && !released; ++retry) {
        @autoreleasepool { released = !probe && !member; }
        if (!released) usleep(1000);
    }
    check(released, "completed work releases the old snapshot");
    return 0;
}

int main(int argc, char **argv) { @autoreleasepool {
    if (argc != 2 || geteuid() == 0) return 64;
    if (NSProcessInfo.processInfo.thermalState >= NSProcessInfoThermalStateSerious) return 75;
    id<MTLDevice> d = provider(argv[1], NULL);
    if (!d || !singleProvider()) return problem("provider identity", nil);
    NSString *src = @"#include <metal_stdlib>\nusing namespace metal;\n"
        "kernel void write_words(device uint *out [[buffer(0)]], uint i [[thread_position_in_grid]]) {"
        " out[i] = i * 13u + 73u; }";
    NSError *err = nil;
    id<MTLLibrary> lib = [d newLibraryWithSource:src options:nil error:&err];
    if (!lib) return problem("library", err);
    id<MTLComputePipelineState> pipeline =
        [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"write_words"] error:&err];
    if (!pipeline) return problem("compute pipeline", err);
    membership(d);
    int mode = atoi(getenv("NVMTL_USE_LIST") ?: "0");
    void *libvk = dlopen("/Library/GPUBundles/nvmtl-xe/libvulkan_intel.dylib", RTLD_NOLOAD | RTLD_LOCAL | RTLD_NOW);
    ListCheck stats = libvk ? (ListCheck)dlsym(libvk, "xegfx_anv_list_check") : NULL;
    if (mode && !stats) return problem("missing ANV use-list instrumentation", nil);
    for (int i = 0; i != 4; ++i) @autoreleasepool {
        int rc = lifetime(d, pipeline, i >= 2, i & 1, stats, mode);
        if (rc) return rc;
    }
    check(singleProvider(), "one XeGfx image");
    return failed != 0;
} }
