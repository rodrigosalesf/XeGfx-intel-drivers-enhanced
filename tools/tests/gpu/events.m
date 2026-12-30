// SPDX-License-Identifier: BSD-2-Clause
// Test real queue submission and shared memory visibility with no window.
#import "xe_provider.h"

enum { N = 256, BYTES = N * sizeof(uint32_t) };
static BOOL matches(id<MTLBuffer> buffer, uint32_t mask) {
    const uint32_t *words = buffer.contents;
    if (!words) return NO;
    for (unsigned i = 0; i < N; ++i) if (words[i] != ((i * 19u) ^ mask)) return NO;
    return YES;
}

static int handshake(id<MTLDevice> dev, id<MTLBuffer> src, id<MTLBuffer> dst) {
    NSError *err = nil;
    NSString *shader = @"#include <metal_stdlib>\nusing namespace metal;\n"
        "kernel void publish(device uint *out [[buffer(0)]], uint tid [[thread_position_in_grid]]) {"
        " out[tid] = (tid * 19u) ^ 0xabcd1023u; }";
    id<MTLLibrary> lib = [dev newLibraryWithSource:shader options:nil error:&err];
    if (!lib) return problem("MSL library", err);
    id<MTLComputePipelineState> pipeline =
        [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"publish"] error:&err];
    if (!pipeline) return problem("compute pipeline", err);
    id<MTLSharedEvent> event = [dev newSharedEvent];
    id<MTLCommandBuffer> cb = [[dev newCommandQueue] commandBuffer];
    if (!event || !cb) return problem("command buffer or shared event", nil);
    check(![event waitUntilSignaledValue:1 timeoutMS:0] && ![event waitUntilSignaledValue:1 timeoutMS:10],
          "zero and bounded waits on an unsignaled event");
    dispatch_queue_t q = dispatch_queue_create("xe.events.test", DISPATCH_QUEUE_SERIAL);
    MTLSharedEventListener *listener = [[MTLSharedEventListener alloc] initWithDispatchQueue:q];
    __block unsigned count = 0;
    __block BOOL visible = NO;
    const uint64_t first = (1ull << 34) + 7;
    [event notifyListener:listener atValue:first block:^(id<MTLSharedEvent> e, uint64_t value) {
        count++;
        visible = value == first && matches(src, 0xabcd1023u);
        uint32_t *words = src.contents;
        for (unsigned i = 0; i < N; ++i) words[i] ^= 0x02468aceu;
        e.signaledValue = first + 1;
    }];
    id<MTLComputeCommandEncoder> c = [cb computeCommandEncoder];
    [c setComputePipelineState:pipeline];
    [c setBuffer:src offset:0 atIndex:0];
    [c dispatchThreadgroups:MTLSizeMake(N / 32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
    [c endEncoding];
    [cb encodeSignalEvent:event value:first];
    [cb encodeWaitForEvent:event value:first + 1];
    id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
    [blit copyFromBuffer:src sourceOffset:0 toBuffer:dst destinationOffset:0 size:BYTES];
    [blit endEncoding];
    [cb encodeSignalEvent:event value:first + 2];
    [cb commit];
    if (![event waitUntilSignaledValue:first + 2 timeoutMS:5000]) return problem("GPU/CPU round trip", cb.error);
    [cb waitUntilCompleted];
    dispatch_sync(q, ^{});
    check(count == 1 && visible, "listener observed every GPU write once before acknowledging");
    check(cb.status == MTLCommandBufferStatusCompleted && matches(dst, 0xabcd1023u ^ 0x02468aceu),
          "GPU observed the CPU acknowledgement and all replacements");
    event.signaledValue = 2;
    check([event waitUntilSignaledValue:first + 2 timeoutMS:0] && event.signaledValue == first + 2,
          "a lower CPU signal cannot rewind a 64-bit event");
    [event notifyListener:listener atValue:first block:^(id<MTLSharedEvent> e, uint64_t v) {
        if (v == first + 2 && v == e.signaledValue) count++;
    }];
    dispatch_sync(q, ^{});
    check(count == 2, "a listener added after completion sees the current value");
    return 0;
}

static int queues(id<MTLDevice> dev, id<MTLBuffer> src, id<MTLBuffer> dst) {
    id<MTL4CommandQueue> read = [dev newMTL4CommandQueue];
    id<MTL4CommandQueue> write = [dev newMTL4CommandQueue];
    id<MTLSharedEvent> ready = [dev newSharedEvent], done = [dev newSharedEvent];
    id<MTL4CommandAllocator> alloc = [dev newCommandAllocator];
    id<MTL4CommandBuffer> cb = [dev newCommandBuffer];
    if (!read || !write || !ready || !done || !alloc || !cb) return problem("Metal 4 queues", nil);

    // Record first. The queue is known only at commit. A common reservation
    // list strands the signal behind its waiter, even for disjoint queues.
    memset(src.contents, 0, BYTES);
    memset(dst.contents, 0xa5, BYTES);
    [cb beginCommandBufferWithAllocator:alloc];
    id<MTL4ComputeCommandEncoder> e = [cb computeCommandEncoder];
    [e copyFromBuffer:src sourceOffset:0 toBuffer:dst destinationOffset:0 size:BYTES];
    [e endEncoding];
    [cb endCommandBuffer];
    [read waitForEvent:ready value:11];
    [read commit:&cb count:1];
    [read signalEvent:done value:21];
    check(![done waitUntilSignaledValue:21 timeoutMS:30] && ((uint32_t *)dst.contents)[0] == 0xa5a5a5a5u,
          "a Metal 4 queue wait holds the following copy and signal");
    id<MTLBuffer> input = [dev newBufferWithLength:BYTES options:MTLResourceStorageModeShared];
    id<MTL4CommandBuffer> producer = [dev newCommandBuffer];
    id<MTL4CommandAllocator> other = [dev newCommandAllocator];
    if (!input.contents || !producer || !other) {
        ready.signaledValue = 11;
        return problem("producer allocation", nil);
    }
    for (unsigned i = 0; i < N; ++i) ((uint32_t *)input.contents)[i] = (i * 19u) ^ 0x82460011u;
    [producer beginCommandBufferWithAllocator:other];
    id<MTL4ComputeCommandEncoder> p = [producer computeCommandEncoder];
    [p copyFromBuffer:input sourceOffset:0 toBuffer:src destinationOffset:0 size:BYTES];
    [p endEncoding];
    [producer endCommandBuffer];
    [write commit:&producer count:1];
    [write signalEvent:ready value:11];
    BOOL progressed = [done waitUntilSignaledValue:21 timeoutMS:2500];
    check(progressed, "a later signal from another Metal 4 queue releases its consumer");
    if (!progressed) {
        // Do not leave a blocked test command behind on a failing provider.
        ready.signaledValue = 11;
        if (![done waitUntilSignaledValue:21 timeoutMS:2500]) return problem("draining queues", nil);
    }
    check(ready.signaledValue == 11 && matches(src, 0x82460011u) && matches(dst, 0x82460011u),
          "the Metal 4 producer and consumer publish all 256 words in order");
    if (!progressed) return 1;

    // An uncommitted recording must not take a slot from a global 64-entry
    // queue. Exercise abandonment as well as reuse after a completed commit.
    @autoreleasepool {
        NSMutableArray *recorded = [NSMutableArray new];
        for (unsigned i = 0; i != 72; ++i) {
            id<MTL4CommandBuffer> r = [dev newCommandBuffer];
            if (!r) return problem("independent recording", nil);
            [r beginCommandBufferWithAllocator:alloc];
            [r endCommandBuffer];
            [recorded addObject:r];
        }
        [cb beginCommandBufferWithAllocator:alloc];
        [cb endCommandBuffer];
        [write commit:&cb count:1];
        [write signalEvent:done value:22];
        check(recorded.count == 72 && [done waitUntilSignaledValue:22 timeoutMS:2500],
              "unsubmitted recordings leave capacity for reuse on a different queue");
    }
    return 0;
}

int main(int argc, char **argv) { @autoreleasepool {
    if (argc != 2 || geteuid() == 0) return 64;
    if (NSProcessInfo.processInfo.thermalState >= NSProcessInfoThermalStateSerious) return 75;
    id<MTLDevice> d = provider(argv[1], NULL);
    if (!d || !singleProvider()) return problem("provider identity", nil);
    id<MTLBuffer> src = [d newBufferWithLength:BYTES options:MTLResourceStorageModeShared];
    id<MTLBuffer> dst = [d newBufferWithLength:BYTES options:MTLResourceStorageModeShared];
    if (!src.contents || !dst.contents) return problem("shared buffers", nil);
    int status = handshake(d, src, dst);
    if (!status) status = queues(d, src, dst);
    check(singleProvider(), "only the selected XeGfx provider ran");
    return status ? status : failed != 0;
} }
