// SPDX-License-Identifier: BSD-2-Clause
// Two Metal queues write the same BGRA IOSurface. No WindowServer hooks or
// display transactions. CPU readback independently checks every byte.
#include "xe_provider.h"
#import <IOSurface/IOSurface.h>
enum { W=240, H=128, Pitch=1024, Padding=0xd3, Count=24 };

static NSString *const source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
    @"kernel void rows(texture2d<float,access::write> t [[texture(0)]],"
    @" constant uint &s [[buffer(0)]],uint2 p [[thread_position_in_grid]]) {"
    @" uint4 c=uint4((p.x*5u+s)&255u,(p.y*7u+s)&255u,(p.x^p.y^s)&255u,255u);"
    @" t.write(float4(c)/255.0f,p); }";

static unsigned mismatch(IOSurfaceRef surface, unsigned seed) {
    if (IOSurfaceLock(surface,kIOSurfaceLockReadOnly,NULL)) return ~0u;
    unsigned diff=0;
    const uint8_t *bytes=IOSurfaceGetBaseAddress(surface);
    if (!bytes) diff=~0u;
    else for (unsigned y=0;y<H;y++) {
        const uint8_t *row=bytes+y*Pitch;
        for (unsigned x=0;x<W;x++) {
            const uint8_t *p=row+4*x;
            diff+=(p[0]!=((x^y^seed)&255) || p[1]!=((7*y+seed)&255) ||
                   p[2]!=((5*x+seed)&255) || p[3]!=255);
        }
        for (unsigned i=4*W;i<Pitch;i++) diff+=row[i]!=Padding;
    }
    return IOSurfaceUnlock(surface,kIOSurfaceLockReadOnly,NULL) ? ~0u : diff;
}

static int exercise(id<MTLDevice> d) {
    NSDictionary *config=@{(__bridge id)kIOSurfaceWidth:@(W),(__bridge id)kIOSurfaceHeight:@(H),
        (__bridge id)kIOSurfaceBytesPerElement:@4,(__bridge id)kIOSurfaceBytesPerRow:@(Pitch),
        (__bridge id)kIOSurfacePixelFormat:@(0x42475241)};
    IOSurfaceRef surface=IOSurfaceCreate((__bridge CFDictionaryRef)config);
    if (!surface) return problem("IOSurface creation",nil);
    __attribute__((objc_precise_lifetime)) id keep=CFBridgingRelease(surface);
    (void)keep;
    if (IOSurfaceGetBytesPerRow(surface)!=Pitch || IOSurfaceGetAllocSize(surface)<Pitch*H ||
        IOSurfaceLock(surface,0,NULL)) return problem("IOSurface mapping",nil);
    memset(IOSurfaceGetBaseAddress(surface),Padding,Pitch*H);
    if (IOSurfaceUnlock(surface,0,NULL)) return problem("IOSurface unlock",nil);
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                               width:W height:H mipmapped:NO];
    desc.storageMode=MTLStorageModeShared;
    desc.usage=MTLTextureUsageShaderRead|MTLTextureUsageShaderWrite;
    id<MTLTexture> dst=[d newTextureWithDescriptor:desc iosurface:surface plane:0];
    id<MTLCommandQueue> queues[]={[d newCommandQueue],[d newCommandQueue]};
    id<MTLSharedEvent> gate=[d newSharedEvent];
    if (!dst || !queues[0] || !queues[1] || queues[0]==queues[1] || !gate)
        return problem("two queues, shared event and target",nil);
    NSError *error=nil;
    id<MTLLibrary> lib=[d newLibraryWithSource:source options:nil error:&error];
    if (!lib) return problem("surface library",error);
    id<MTLComputePipelineState> pso=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"rows"] error:&error];
    if (!pso) return problem("surface pipeline",error);

    unsigned bad=0;
    for (unsigned i=0;i<Count;++i) @autoreleasepool {
        const uint32_t seed=13+37*i;
        id<MTLCommandBuffer> cb=[queues[i&1] commandBuffer];
        [cb encodeWaitForEvent:gate value:i+1];
        id<MTLComputeCommandEncoder> enc=[cb computeCommandEncoder];
        if (!enc) return problem("surface command",nil);
        [enc setComputePipelineState:pso];
        [enc setTexture:dst atIndex:0];
        [enc setBytes:&seed length:sizeof seed atIndex:0];
        [enc dispatchThreadgroups:MTLSizeMake(W/8,H/8,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
        [enc endEncoding];
        dispatch_semaphore_t done=dispatch_semaphore_create(0);
        [cb addCompletedHandler:^(id<MTLCommandBuffer> unused) {
            (void)unused;
            dispatch_semaphore_signal(done);
        }];
        // A surface commit can itself wait for execution. Keep the signal
        // on a different thread from the commit and bound both waits.
        dispatch_semaphore_t entered=dispatch_semaphore_create(0);
        dispatch_semaphore_t returned=dispatch_semaphore_create(0);
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
            dispatch_semaphore_signal(entered);
            [cb commit];
            dispatch_semaphore_signal(returned);
        });
        if (dispatch_semaphore_wait(entered,dispatch_time(DISPATCH_TIME_NOW,NSEC_PER_SEC)))
            return problem("commit thread",nil);
        // Release each queue only after a bounded negative completion check.
        if (!dispatch_semaphore_wait(done,dispatch_time(DISPATCH_TIME_NOW,2*NSEC_PER_MSEC)))
            return problem("producer completed before signal",cb.error);
        gate.signaledValue=i+1;
        if (dispatch_semaphore_wait(done,dispatch_time(DISPATCH_TIME_NOW,5*NSEC_PER_SEC)) ||
            dispatch_semaphore_wait(returned,dispatch_time(DISPATCH_TIME_NOW,5*NSEC_PER_SEC)) ||
            cb.status!=MTLCommandBufferStatusCompleted) return problem("producer completion",cb.error);
        const unsigned diff=mismatch(surface,seed);
        if (diff==~0u) return problem("CPU readback",nil);
        if (diff) fprintf(stderr,"queue %u pass %u mismatches %u\n",i&1,i,diff);
        bad+=diff;
    }
    printf("queues=2 completions=%u pixels=%u padding_bytes=%u mismatches=%u\n",
           Count,Count*W*H,Count*H*(Pitch-4*W),bad);
    check(!bad,"delayed BGRA writes alternate queues and preserve every padded row");
    return 0;
}
int main(int argc,char **argv) { @autoreleasepool {
    if (argc!=2 || geteuid()==0) return 64;
    if (NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
    id<MTLDevice> d=provider(argv[1],NULL);
    if (!d || !singleProvider()) return problem("provider identity",nil);
    const int result=exercise(d);
    check(singleProvider(),"only the selected XeGfx provider ran");
    return result ? result : failed!=0;
} }
