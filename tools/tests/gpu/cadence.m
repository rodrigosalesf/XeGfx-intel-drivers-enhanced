// SPDX-License-Identifier: BSD-2-Clause
// Pace a moving offscreen pattern with the actual main display clock.
// Exercise asynchronous library creation while the caller is drawing.
// This measures application work and completion, never presentation.
#import "xe_provider.h"
#import <CoreGraphics/CoreGraphics.h>
#import <CoreVideo/CoreVideo.h>
#include <stdatomic.h>
#include <time.h>

enum { W=512, H=512, Warm=12, Frames=96, Every=6, Variants=Frames/Every, MaxTicks=4096 };
static uint64_t ticks[MaxTicks], submitted[Variants], returned[Variants], ready[Variants];
static _Atomic unsigned tickCount, callbacks, bad;
static dispatch_semaphore_t gate;
static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

static CVReturn tick(CVDisplayLinkRef link,const CVTimeStamp *a,const CVTimeStamp *b,
                     CVOptionFlags flags,CVOptionFlags *out,void *unused) {
    (void)link; (void)a; (void)b; (void)flags; (void)out; (void)unused;
    unsigned i=atomic_load_explicit(&tickCount,memory_order_relaxed);
    if (i<MaxTicks) {
        ticks[i]=now();
        atomic_store_explicit(&tickCount,i+1,memory_order_release);
        dispatch_semaphore_signal(gate);
    }
    return kCVReturnSuccess;
}

// A new stripe rolls over a changing gradient. Each library changes both
// the entry point and the arithmetic. Recheck each distinct compiled result.
static NSString *source(unsigned key) {
    return [NSString stringWithFormat:@"#include <metal_stdlib>\nusing namespace metal;\n"
        "kernel void slide%u(device uint *out [[buffer(0)]],constant uint &f [[buffer(1)]],"
        "uint2 xy [[thread_position_in_grid]]) {"
        "uint u=(xy.x+f*5u)&511u; uint v=(xy.y+f*3u)&511u;"
        "uint t=(u<80u?203u:97u)+%uu;"
        "out[xy.y*512u+xy.x]=0xff000000u|((v+t)&255u)|(((u+t)&255u)<<8)|(((u^v^t)&255u)<<16); }",
        key,key*11u];
}

static id<MTLComputePipelineState> pipeline(id<MTLDevice> d,id<MTLLibrary> lib,unsigned key) {
    NSError *err=nil;
    id<MTLFunction> fn=[lib newFunctionWithName:[NSString stringWithFormat:@"slide%u",key]];
    return fn ? [d newComputePipelineStateWithFunction:fn error:&err] : nil;
}
static uint64_t draw(id<MTLCommandQueue> q,id<MTLComputePipelineState> ps,id<MTLBuffer> out,uint32_t frame) {
    if (!ps) return 0;
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLComputeCommandEncoder> enc=[cb computeCommandEncoder];
    if (!enc) return 0;
    [enc setComputePipelineState:ps];
    [enc setBuffer:out offset:0 atIndex:0];
    [enc setBytes:&frame length:4 atIndex:1];
    [enc dispatchThreadgroups:MTLSizeMake(W/16,H/8,1) threadsPerThreadgroup:MTLSizeMake(16,8,1)];
    [enc endEncoding];
    [cb commit]; [cb waitUntilCompleted];
    return cb.status==MTLCommandBufferStatusCompleted && !cb.error ? now() : 0;
}
static BOOL verify(id<MTLBuffer> out,unsigned frame,unsigned key) {
    const uint32_t *p=out.contents;
    for (unsigned y=0;y<H;y++) for (unsigned x=0;x<W;x++) {
        unsigned u=(x+frame*5)%W, v=(y+frame*3)%H;
        unsigned t=(u<80?203:97)+key*11;
        uint32_t expected=0xff000000u+((v+t)%256)+((u+t)%256)*256+((u^v^t)%256)*65536;
        if (p[y*W+x]!=expected) {
            fprintf(stderr,"mismatch key=%u frame=%u x=%u y=%u\n",key,frame,x,y);
            return NO;
        }
    }
    return YES;
}

int main(int argc,char **argv) { @autoreleasepool {
    if (argc!=2 || geteuid()==0 || NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
    setbuf(stdout,NULL);
    id<MTLDevice> d=provider(argv[1],NULL);
    if (!d || !singleProvider() || !NSThread.isMainThread) return problem("provider",nil);
    NSError *error=nil;
    id<MTLLibrary> base=[d newLibraryWithSource:source(0) options:nil error:&error];
    id<MTLComputePipelineState> ps=pipeline(d,base,0);
    id<MTLCommandQueue> q=[d newCommandQueue];
    id<MTLBuffer> out=[d newBufferWithLength:W*H*4 options:MTLResourceStorageModeShared];
    if (!ps || !q || !out.contents) return problem("viewport",error);
    NSMutableDictionary<NSNumber *,id<MTLLibrary>> *libraries=[NSMutableDictionary new];
    dispatch_group_t group=dispatch_group_create();
    CGDirectDisplayID display=CGMainDisplayID();
    if (!display || !CGDisplayIsActive(display) || CGDisplayIsAsleep(display)) return 75;
    CVDisplayLinkRef link=NULL;
    if (CVDisplayLinkCreateWithCGDisplay(display,&link) || !link) return 2;
    CVTime nominal=CVDisplayLinkGetNominalOutputVideoRefreshPeriod(link);
    if (nominal.timeValue<=0 || nominal.timeScale<=0 || (nominal.flags&kCVTimeIsIndefinite)) return 3;
    gate=dispatch_semaphore_create(0);
    if (CVDisplayLinkSetOutputCallback(link,tick,NULL) || CVDisplayLinkStart(link)) return 4;
    printf("period %lld %d\n",(long long)nominal.timeValue,nominal.timeScale);
    unsigned previous=0;
    for (unsigned j=0;j<Warm+Frames;j++) @autoreleasepool {
        if (j%12==0 && NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
        const BOOL request=j>=Warm && (j-Warm)%Every==0;
        const unsigned key=request ? (j-Warm)/Every : 0;
        NSString *text=request ? source(key+1) : nil;
        // Skip already elapsed callbacks rather than drawing stale frames
        // back to back. Count their elapsed periods in the raw samples.
        unsigned current=atomic_load_explicit(&tickCount,memory_order_acquire);
        if (current==MaxTicks) return 5;
        unsigned index=current;
        while (index==current) {
            if (dispatch_semaphore_wait(gate,dispatch_time(DISPATCH_TIME_NOW,3*NSEC_PER_SEC))) _exit(75);
            index=atomic_load_explicit(&tickCount,memory_order_acquire);
        }
        uint64_t begin=now();
        if (request) {
            dispatch_group_enter(group);
            submitted[key]=now();
            [d newLibraryWithSource:text options:nil completionHandler:^(id<MTLLibrary> lib,NSError *err) {
                uint64_t when=now();
                @synchronized (libraries) {
                    if (!lib || err || libraries[@(key)] || NSThread.isMainThread) atomic_fetch_add(&bad,1);
                    else { libraries[@(key)]=lib; ready[key]=when; }
                }
                atomic_fetch_add(&callbacks,1);
                dispatch_group_leave(group);
            }];
            returned[key]=now();
        }
        uint64_t end=draw(q,ps,out,j);
        if (!end || !verify(out,j,0)) return 6;
        if (j>=Warm) printf("frame %u %u %llu %llu %llu %u\n",j-Warm,index-previous,
            begin-ticks[index-1],end-begin,request ? returned[key]-submitted[key] : 0,W*H);
        previous=index;
    }
    CVReturn stop=CVDisplayLinkStop(link);
    BOOL stable=display==CGMainDisplayID() && CVDisplayLinkGetCurrentCGDisplay(link)==display;
    CVDisplayLinkRelease(link);
    if (stop || !stable) return 7;
    if (dispatch_group_wait(group,dispatch_time(DISPATCH_TIME_NOW,20*NSEC_PER_SEC))) _exit(75);
    if (atomic_load(&bad) || atomic_load(&callbacks)!=Variants || libraries.count!=Variants) return 8;
    for (unsigned k=0;k<Variants;++k) @autoreleasepool {
        id<MTLComputePipelineState> result=pipeline(d,libraries[@(k)],k+1);
        if (!draw(q,result,out,k) || !verify(out,k,k+1)) return 9;
        printf("library %u %llu %u\n",k,ready[k]-submitted[k],W*H);
    }
    check(singleProvider(),"cadence used one provider");
    return failed!=0;
}}
