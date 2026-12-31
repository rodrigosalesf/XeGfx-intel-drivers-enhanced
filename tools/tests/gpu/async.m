// SPDX-License-Identifier: BSD-2-Clause
// Submit from the main thread, reuse mutable inputs at once and run the
// resulting specializations. A single compiler worker must remain reentrant.
#import "xe_provider.h"
#include <stdatomic.h>
#include <time.h>

enum { Count=12, Words=256 };
static _Atomic unsigned callbacks, onMain, errors;
static void received(void) {
    atomic_fetch_add(&callbacks,1);
    if (NSThread.isMainThread) atomic_fetch_add(&onMain,1);
}
static void waitFor(dispatch_semaphore_t gate) {
    if (dispatch_semaphore_wait(gate,dispatch_time(DISPATCH_TIME_NOW,20*NSEC_PER_SEC))) _exit(75);
}
static void waitAll(dispatch_group_t group) {
    if (dispatch_group_wait(group,dispatch_time(DISPATCH_TIME_NOW,30*NSEC_PER_SEC))) _exit(75);
}

static BOOL execute(id<MTLDevice> d,id<MTLCommandQueue> q,id<MTLFunction> f,uint32_t add) {
    NSError *err=nil;
    id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:f error:&err];
    id<MTLBuffer> out=[d newBufferWithLength:Words*4 options:MTLResourceStorageModeShared];
    if (!ps || !out.contents) return NO;
    memset(out.contents,0xa5,Words*4);
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLComputeCommandEncoder> e=[cb computeCommandEncoder];
    [e setComputePipelineState:ps];
    [e setBuffer:out offset:0 atIndex:0];
    [e dispatchThreadgroups:MTLSizeMake(Words/32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
    [e endEncoding];
    [cb commit]; [cb waitUntilCompleted];
    if (cb.status!=MTLCommandBufferStatusCompleted || cb.error) return NO;
    const uint32_t *p=out.contents;
    for (uint32_t i=0;i<Words;++i) if (p[i]!=i*17u+add) return NO;
    return YES;
}

int main(int argc,char **argv) { @autoreleasepool {
    if (argc!=2 || geteuid()==0 || NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
    setbuf(stdout,NULL);
    id<MTLDevice> d=provider(argv[1],NULL);
    if (!d || !singleProvider() || !NSThread.isMainThread) return problem("provider",nil);
    dispatch_semaphore_t ready=dispatch_semaphore_create(0);
    NSMutableString *src=[@"#include <metal_stdlib>\nusing namespace metal;\n"
        "constant uint add [[function_constant(1)]];\n"
        "kernel void tint(device uint *out [[buffer(0)]],uint i [[thread_position_in_grid]])"
        "{out[i]=i*MULTIPLIER+add;}" mutableCopy];
    MTLCompileOptions *options=[MTLCompileOptions new];
    options.preprocessorMacros=@{@"MULTIPLIER":@17};
    __block id<MTLLibrary> lib;
    __block NSError *error;
    [d newLibraryWithSource:src options:options completionHandler:^(id<MTLLibrary> l,NSError *e) {
        received();
        lib=l; error=e;
        dispatch_semaphore_signal(ready);
    }];
    [src setString:@"#error reused source"];
    options.preprocessorMacros=@{@"MULTIPLIER":@42};
    waitFor(ready);
    if (!lib) return problem("source library",error);
    check(!atomic_load(&onMain),"library completion off main");

    dispatch_group_t group=dispatch_group_create();
    NSMutableDictionary<NSNumber *, id<MTLFunction>> *results=[NSMutableDictionary new];
    MTLFunctionConstantValues *values=[MTLFunctionConstantValues new];
    MTLFunctionDescriptor *desc=[MTLFunctionDescriptor functionDescriptor];
    for (unsigned j=0;j<Count;j++) @autoreleasepool {
        uint32_t add=1009u*j+3;
        [values setConstantValue:&add type:MTLDataTypeUInt atIndex:1];
        NSMutableString *name=[@"tint" mutableCopy];
        dispatch_group_enter(group);
        void (^done)(id<MTLFunction>,NSError *)=^(id<MTLFunction> f,NSError *e) {
            received();
            @synchronized (results) {
                if (!f || e || results[@(j)]) atomic_fetch_add(&errors,1);
                else results[@(j)]=f;
            }
            dispatch_group_leave(group);
        };
        if (j&1) {
            desc.name=name;
            desc.constantValues=values;
            [lib newFunctionWithDescriptor:desc completionHandler:done];
        } else [lib newFunctionWithName:name constantValues:values completionHandler:done];
        [name setString:@"reused"];
        [values reset];
        desc.name=@"missing";
        desc.constantValues=nil;
    }
    waitAll(group);
    check(results.count==Count && !atomic_load(&errors),"all direct and descriptor specializations completed exactly once");
    check(!atomic_load(&onMain),"function completions off main");
    id<MTLCommandQueue> q=[d newCommandQueue];
    unsigned good=0;
    for (unsigned j=0;j<Count;++j) @autoreleasepool {
        if (results[@(j)] && execute(d,q,results[@(j)],1009u*j+3)) good++;
    }
    printf("variants=%u/%u words=%u\n",good,Count,good*Words);
    check(good==Count,"source, options, names, constants and descriptors captured by value");

    // A callback may synchronously wait for a second compilation. Never
    // occupy the only compiler slot while calling an application block.
    dispatch_group_enter(group);
    [lib newFunctionWithDescriptor:desc completionHandler:^(id<MTLFunction> f,NSError *e) {
        received();
        if (f || !e) atomic_fetch_add(&errors,1);
        dispatch_semaphore_t nested=dispatch_semaphore_create(0);
        [d newLibraryWithSource:@"#error expected rejection\n" options:nil completionHandler:^(id<MTLLibrary> bad,NSError *why) {
            received();
            if (bad || !why) atomic_fetch_add(&errors,1);
            dispatch_semaphore_signal(nested);
        }];
        waitFor(nested);
        dispatch_group_leave(group);
    }];
    waitAll(group);
    printf("callbacks=%u main=%u errors=%u\n",atomic_load(&callbacks),atomic_load(&onMain),atomic_load(&errors));
    check(atomic_load(&callbacks)==Count+3 && !atomic_load(&onMain) && !atomic_load(&errors),
          "nested callbacks and invalid source/function return errors off main");
    check(singleProvider(),"only one provider");
    return failed!=0;
}}
