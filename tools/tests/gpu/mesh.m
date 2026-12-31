// SPDX-License-Identifier: BSD-2-Clause
// Exercise Metal mesh and object stages lowered to compute and a vertex
// draw. These checks do not require or demonstrate a native mesh extension.
#import "xe_provider.h"
#import <objc/runtime.h>
#include <time.h>

static NSString *const source=@"#include <metal_stdlib>\nusing namespace metal;\n"
    "struct V { float4 p [[position]]; float4 tint; };"
    "struct Payload { uint green; };"
    "using Triangle=metal::mesh<V,void,3,1,topology::triangle>;"
    "fragment float4 shade(V v [[stage_in]]) { return v.tint; }"
    "[[object]] void launch(object_data Payload &data [[payload]],mesh_grid_properties grid,"
    " constant uint &k [[buffer(0)]]) {"
    " data.green=k+7; grid.set_threadgroups_per_grid(uint3(k ? 1u : 0u,1,1)); }\n"
    "#define EMIT(greenValue) \\\n"
    " out.set_primitive_count(1); \\\n"
    " for (uint n=0;n!=3;n++) { \\\n"
    "   V v; v.p=float4(n==1?3.f:-1.f,n==2?3.f:-1.f,0.f,1.f); \\\n"
    "   v.tint=float4(float(red),float(greenValue),155.f,255.f)/255.f; \\\n"
    "   out.set_vertex(n,v); out.set_index(n,n); }\n"
    "[[mesh]] void paint(Triangle out, constant uint &red [[buffer(0)]]) { EMIT(43) }\n"
    "[[mesh]] void receive(Triangle out, const object_data Payload &data [[payload]],"
    " constant uint &red [[buffer(0)]],device atomic_uint *hits [[buffer(1)]]) {"
    " atomic_fetch_add_explicit(hits,1u,memory_order_relaxed); EMIT(data.green) }\n";

// Never run the indirect object path on an older provider. That path
// lost the Vulkan device on the reference Intel notebook.
static BOOL bounded(id<MTLRenderPipelineState> ps,NSUInteger capacity) {
    SEL sel=NSSelectorFromString(@"nvmtlBoundedObjectCapacity");
    if (!ps || !class_getInstanceMethod(object_getClass(ps),sel)) return NO;
    return ((NSUInteger(*)(id,SEL))objc_msgSend)(ps,sel)==capacity;
}

static BOOL draw(id<MTLDevice> d, id<MTLRenderPipelineState> ps, BOOL object, unsigned step) {
    enum { W=64, H=32 };
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
        width:W height:H mipmapped:NO];
    td.storageMode=MTLStorageModePrivate; td.usage=MTLTextureUsageRenderTarget;
    id<MTLTexture> target=[d newTextureWithDescriptor:td];
    id<MTLBuffer> read=[d newBufferWithLength:W*H*4 options:MTLResourceStorageModeShared];
    id<MTLCommandQueue> q=[d newCommandQueue];
    if (!target || !ps || !read.contents || !q || (object && !bounded(ps,3))) return NO;
    id<MTLBuffer> hits=[d newBufferWithLength:16 options:MTLResourceStorageModeShared];
    if (!hits.contents) return NO;
    memset(hits.contents,0,16);
    memset(read.contents,0xa5,W*H*4);
    MTLRenderPassDescriptor *pass=[MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture=target;
    pass.colorAttachments[0].loadAction=MTLLoadActionClear;
    pass.colorAttachments[0].storeAction=MTLStoreActionStore;
    pass.colorAttachments[0].clearColor=MTLClearColorMake(1,0,1,1);
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLRenderCommandEncoder> enc=[cb renderCommandEncoderWithDescriptor:pass];
    if (!enc) return NO;
    [enc setRenderPipelineState:ps];
    BOOL culled=object && step==2;
    uint32_t seed=culled ? 0 : 67+step*13, red=17+step*41;
    // The object and mesh stages must not overwrite each other's slot 0.
    if (object) {
        [enc setObjectBytes:&seed length:sizeof seed atIndex:0];
        [enc setMeshBuffer:hits offset:0 atIndex:1];
    }
    [enc setMeshBytes:&red length:sizeof red atIndex:0];
    MTLSize one=MTLSizeMake(1,1,1);
    [enc drawMeshThreadgroups:one threadsPerObjectThreadgroup:one threadsPerMeshThreadgroup:one];
    [enc endEncoding];
    id<MTLBlitCommandEncoder> b=[cb blitCommandEncoder];
    [b copyFromTexture:target sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
            sourceSize:MTLSizeMake(W,H,1) toBuffer:read destinationOffset:0
            destinationBytesPerRow:W*4 destinationBytesPerImage:W*H*4];
    [b endEncoding];
    [cb commit]; [cb waitUntilCompleted];
    if (cb.status!=MTLCommandBufferStatusCompleted || cb.error) return NO;
    const uint32_t expected=culled ? 0xffff00ffu : 0xff00009bu|(red<<16)|((object ? seed+7 : 43u)<<8);
    const uint32_t *pixels=read.contents;
    unsigned wrong=0;
    for (unsigned i=0;i<W*H;i++) wrong+=pixels[i]!=expected;
    printf("object=%d step=%u pixels=%u wrong=%u first=%08x expected=%08x\n",
           object,step,W*H,wrong,pixels[0],expected);
    uint32_t launched=*(const uint32_t *)hits.contents;
    if (object) printf("mesh side effects=%u expected=%u\n",launched,culled ? 0u : 1u);
    return !wrong && launched==(object && !culled ? 1u : 0u);
}

static MTLMeshRenderPipelineDescriptor *descriptor(id<MTLLibrary> lib, BOOL object) {
    MTLMeshRenderPipelineDescriptor *desc=[MTLMeshRenderPipelineDescriptor new];
    desc.meshFunction=[lib newFunctionWithName:object ? @"receive" : @"paint"];
    desc.fragmentFunction=[lib newFunctionWithName:@"shade"];
    desc.maxTotalThreadsPerMeshThreadgroup=1;
    if (object) {
        desc.objectFunction=[lib newFunctionWithName:@"launch"];
        desc.payloadMemoryLength=sizeof(uint32_t);
        desc.maxTotalThreadsPerObjectThreadgroup=1;
        desc.maxTotalThreadgroupsPerMeshGrid=3;
    }
    desc.colorAttachments[0].pixelFormat=MTLPixelFormatBGRA8Unorm;
    return desc;
}

static BOOL asynchronous(id<MTLDevice> d,id<MTLLibrary> lib,BOOL object) {
    MTLMeshRenderPipelineDescriptor *desc=descriptor(lib,object);
    dispatch_semaphore_t done=dispatch_semaphore_create(0);
    __block id<MTLRenderPipelineState> pipeline;
    __block BOOL valid, refused;
    __block uint64_t ready;
    uint64_t start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    [d newRenderPipelineStateWithMeshDescriptor:desc options:0 completionHandler:
        ^(id<MTLRenderPipelineState> p,MTLRenderPipelineReflection *r,NSError *err) {
            (void)r;
            ready=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            pipeline=p;
            valid=p && !err && !NSThread.isMainThread;
            dispatch_semaphore_t nested=dispatch_semaphore_create(0);
            [d newRenderPipelineStateWithMeshDescriptor:[MTLMeshRenderPipelineDescriptor new] options:0
                completionHandler:^(id<MTLRenderPipelineState> bad,MTLRenderPipelineReflection *unused,NSError *e) {
                    (void)unused;
                    refused=!bad && e && !NSThread.isMainThread;
                    dispatch_semaphore_signal(nested);
                }];
            if (dispatch_semaphore_wait(nested,dispatch_time(DISPATCH_TIME_NOW,5*NSEC_PER_SEC))) _exit(75);
            dispatch_semaphore_signal(done);
        }];
    uint64_t returned=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    [desc reset];
    if (dispatch_semaphore_wait(done,dispatch_time(DISPATCH_TIME_NOW,20*NSEC_PER_SEC))) _exit(75);
    printf("mesh async caller_ns=%llu completion_ns=%llu\n",returned-start,ready-start);
    return valid && refused && draw(d,pipeline,object,3);
}

int main(int argc,char **argv) { @autoreleasepool {
    const BOOL directOnly=argc==3 && !strcmp(argv[2],"--direct-only");
    const BOOL guard=argc==3 && !strcmp(argv[2],"--check-refusal");
    if ((!directOnly && !guard && argc!=2) || geteuid()==0 ||
        NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
    setbuf(stdout,NULL);
    id<MTLDevice> d=provider(argv[1],NULL);
    if (!d || !singleProvider()) return problem("mesh provider",nil);
    NSError *err=nil;
    id<MTLLibrary> lib=[d newLibraryWithSource:source options:nil error:&err];
    if (!lib) return problem("mesh library",err);
    if (guard) {
        // No object draw, even if an old provider accidentally accepts it.
        MTLMeshRenderPipelineDescriptor *desc=descriptor(lib,YES);
        id<MTLRenderPipelineState> ps=[d newRenderPipelineStateWithMeshDescriptor:desc options:0 reflection:nil error:&err];
        NSString *reason=@"Intel object stage unavailable";
        check(!ps && [err.localizedDescription containsString:reason],"Intel object pipeline rejected before submission");
        __block BOOL refused=NO;
        dispatch_semaphore_t done=dispatch_semaphore_create(0);
        [d newRenderPipelineStateWithMeshDescriptor:desc options:0 completionHandler:
            ^(id<MTLRenderPipelineState> candidate,MTLRenderPipelineReflection *unused,NSError *e) {
                (void)unused;
                refused=!candidate && !NSThread.isMainThread && [e.localizedDescription containsString:reason];
                dispatch_semaphore_signal(done);
            }];
        if (dispatch_semaphore_wait(done,dispatch_time(DISPATCH_TIME_NOW,5*NSEC_PER_SEC))) _exit(75);
        check(refused,"asynchronous object pipeline refusal");
    }
    if (directOnly || guard) {
        // Safe with a pre-bounded provider. Only the direct mesh pipeline is
        // created and submitted. The timer stops before draw and readback.
        check(asynchronous(d,lib,NO),"direct mesh descriptor snapshot and nested callbacks off main");
        check(singleProvider(),"mesh used one provider");
        return failed!=0;
    }
    check(asynchronous(d,lib,YES),"mesh descriptor snapshot and nested callbacks off main");
    for (unsigned i=0;i<2;i++) @autoreleasepool {
        MTLMeshRenderPipelineDescriptor *desc=descriptor(lib,i);
        err=nil;
        id<MTLRenderPipelineState> ps=[d newRenderPipelineStateWithMeshDescriptor:desc options:0 reflection:nil error:&err];
        if (!ps) { NSLog(@"mesh pipeline %@",err); }
        check(ps && !err && draw(d,ps,i,0) && draw(d,ps,i,1) && (!i || draw(d,ps,i,2)),
              i ? "object payload and distinct mesh binding" : "mesh direct draw and changed binding");
    }
    err=nil;
    id<MTLRenderPipelineState> refused=[d newRenderPipelineStateWithMeshDescriptor:[MTLMeshRenderPipelineDescriptor new]
                                         options:0 reflection:nil error:&err];
    check(!refused && err,"missing mesh function refused");
    check(singleProvider(),"mesh used one provider");
    return failed!=0;
}}
