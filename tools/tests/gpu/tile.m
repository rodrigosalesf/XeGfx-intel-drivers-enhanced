// SPDX-License-Identifier: BSD-2-Clause
// A clear must reach a Metal imageblock read, then the rewritten compute
// kernel must update the same attachment before the readback.
#import "xe_provider.h"
#import <IOSurface/IOSurface.h>

static NSString *const program=@"#include <metal_stdlib>\nusing namespace metal;\n"
    "struct Pixel { half4 rgba [[color(0)]]; };\n"
    "kernel void recolor(imageblock<Pixel,imageblock_layout_implicit> data,"
    " ushort2 xy [[thread_position_in_threadgroup]]) {"
    " Pixel p=data.read(xy);"
    " p.rgba=half4(p.rgba.g,p.rgba.r,half((xy.x^xy.y)&1),p.rgba.a);"
    " data.write(p,xy); }\n";

static BOOL pixels(id<MTLDevice> d,id<MTLRenderPipelineState> ps,NSUInteger tile,
                   MTLPixelFormat format,MTLTextureUsage usage) {
    enum { W=64, H=32 };
    id<MTLCommandQueue> q=[d newCommandQueue];
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
        width:W height:H mipmapped:NO];
    td.storageMode=MTLStorageModePrivate;
    td.usage=usage;
    id<MTLTexture> t=[d newTextureWithDescriptor:td];
    id<MTLBuffer> out=[d newBufferWithLength:W*H*4 options:MTLResourceStorageModeShared];
    if (!ps || !t || t.usage!=usage || !q || !out.contents) return NO;
    MTLRenderPassDescriptor *rp=[MTLRenderPassDescriptor renderPassDescriptor];
    rp.tileWidth=tile; rp.tileHeight=tile;
    rp.colorAttachments[0].texture=t;
    rp.colorAttachments[0].clearColor=MTLClearColorMake(1,0,0,1);
    rp.colorAttachments[0].storeAction=MTLStoreActionStore;
    // First dispatch must load the clear. The next pass loads the
    // retained color. A final double dispatch must only clear once.
    for (unsigned step=0;step<3;++step) {
        rp.colorAttachments[0].loadAction=step==1 ? MTLLoadActionLoad : MTLLoadActionClear;
        memset(out.contents,0xa5,W*H*4);
        id<MTLCommandBuffer> cb=[q commandBuffer];
        id<MTLRenderCommandEncoder> enc=[cb renderCommandEncoderWithDescriptor:rp];
        if (!enc || enc.tileWidth!=tile || enc.tileHeight!=tile) return NO;
        [enc setRenderPipelineState:ps];
        [enc dispatchThreadsPerTile:MTLSizeMake(tile,tile,1)];
        if (step==2) [enc dispatchThreadsPerTile:MTLSizeMake(tile,tile,1)];
        [enc endEncoding];
        id<MTLBlitCommandEncoder> blit=[cb blitCommandEncoder];
        [blit copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(W,H,1)
                     toBuffer:out destinationOffset:0 destinationBytesPerRow:4*W destinationBytesPerImage:4*W*H];
        [blit endEncoding];
        [cb commit]; [cb waitUntilCompleted];
        if (cb.status!=MTLCommandBufferStatusCompleted || cb.error) return NO;
        unsigned bad=0;
        const uint32_t *p=out.contents;
        for (unsigned y=0;y<H;++y) for (unsigned x=0;x<W;++x) {
            uint32_t bits=(step ? 0xff0000ffu : 0xff00ff00u) | (((x^y)&1u) ? 0xff0000u : 0);
            if (format==MTLPixelFormatBGRA8Unorm)
                bits=(bits&0xff00ff00u) | ((bits&0xff)<<16) | ((bits>>16)&0xff);
            bad+=p[y*W+x]!=bits;
        }
        printf("tile=%lu step=%u pixels=%u wrong=%u first=%08x second=%08x\n",(unsigned long)tile,step,W*H,bad,p[0],p[1]);
        if (bad) return NO;
    }
    return YES;
}

// Two outputs, just one of them BGRA. Swap which slot requires a view,
// and include both masked together. A global swizzle corrupts its neighbor.
static BOOL mixed(id<MTLDevice> d) {
    NSString *src=@"#include <metal_stdlib>\nusing namespace metal;\n"
        "struct Pair { half4 a [[color(0)]]; half4 b [[color(1)]]; };\n"
        "kernel void blendPair(imageblock<Pair,imageblock_layout_implicit> data,"
        " ushort2 xy [[thread_position_in_threadgroup]]) {"
        " Pair p=data.read(xy); half4 x=p.a, y=p.b;"
        " p.a=half4(y.b,x.g,x.r,y.a); p.b=half4(x.b,y.r,y.g,x.a);"
        " data.write(p,xy); }\n";
    NSError *err=nil;
    id<MTLLibrary> lib=[d newLibraryWithSource:src options:nil error:&err];
    id<MTLFunction> kernel=[lib newFunctionWithName:@"blendPair"];
    id<MTLCommandQueue> queue=[d newCommandQueue];
    if (!kernel || !queue) return NO;
    enum { W=64, H=32 };
    const MTLClearColor clear[]={MTLClearColorMake(17/255.,83/255.,151/255.,217/255.),
                                 MTLClearColorMake(38/255.,104/255.,172/255.,238/255.)};
    const uint8_t values[][4]={{172,83,17,238},{151,38,104,217}};
    for (unsigned mask=0;mask<4;mask++) @autoreleasepool {
        MTLTileRenderPipelineDescriptor *desc=[MTLTileRenderPipelineDescriptor new];
        desc.tileFunction=kernel; desc.threadgroupSizeMatchesTileSize=YES;
        MTLRenderPassDescriptor *rp=[MTLRenderPassDescriptor renderPassDescriptor];
        rp.tileWidth=rp.tileHeight=16;
        id<MTLBuffer> dst=[d newBufferWithLength:2*W*H*4 options:MTLResourceStorageModeShared];
        if (!dst.contents) return NO;
        memset(dst.contents,0xa5,2*W*H*4);
        for (unsigned i=0;i<2;i++) {
            MTLPixelFormat format=(mask & (1u<<i)) ? MTLPixelFormatBGRA8Unorm : MTLPixelFormatRGBA8Unorm;
            desc.colorAttachments[i].pixelFormat=format;
            MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                width:W height:H mipmapped:NO];
            td.storageMode=MTLStorageModePrivate; td.usage=MTLTextureUsageRenderTarget;
            rp.colorAttachments[i].texture=[d newTextureWithDescriptor:td];
            if (!rp.colorAttachments[i].texture) return NO;
            rp.colorAttachments[i].loadAction=MTLLoadActionClear;
            rp.colorAttachments[i].clearColor=clear[i];
            rp.colorAttachments[i].storeAction=MTLStoreActionStore;
        }
        id<MTLRenderPipelineState> ps=[d newRenderPipelineStateWithTileDescriptor:desc options:0 reflection:nil error:&err];
        if (!ps) { NSLog(@"pair pipeline %@",err); return NO; }
        id<MTLCommandBuffer> cb=[queue commandBuffer];
        id<MTLRenderCommandEncoder> enc=[cb renderCommandEncoderWithDescriptor:rp];
        if (!enc) return NO;
        [enc setRenderPipelineState:ps];
        [enc dispatchThreadsPerTile:MTLSizeMake(16,16,1)];
        [enc endEncoding];
        id<MTLBlitCommandEncoder> b=[cb blitCommandEncoder];
        for (unsigned i=0;i<2;i++)
            [b copyFromTexture:rp.colorAttachments[i].texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                    sourceSize:MTLSizeMake(W,H,1) toBuffer:dst destinationOffset:i*W*H*4
                    destinationBytesPerRow:W*4 destinationBytesPerImage:W*H*4];
        [b endEncoding];
        [cb commit]; [cb waitUntilCompleted];
        if (cb.status!=MTLCommandBufferStatusCompleted || cb.error) return NO;
        const uint8_t *bytes=dst.contents;
        for (unsigned i=0;i<2;i++) for (unsigned j=0;j<W*H;j++) for (unsigned k=0;k<4;k++) {
            unsigned c=(mask & (1u<<i)) && (k==0 || k==2) ? 2-k : k;
            if (bytes[(i*W*H+j)*4+k]!=values[i][c]) {
                printf("pair mask=%u slot=%u pixel=%u lane=%u got=%u expected=%u\n",
                       mask,i,j,k,bytes[(i*W*H+j)*4+k],values[i][c]);
                return NO;
            }
        }
    }
    return YES;
}

// A successful no-op hides an unsupported attachment. The command must
// report an encoding error before binding an incompatible storage image.
static BOOL refuse(id<MTLDevice> d,id<MTLRenderPipelineState> ps,id<MTLTexture> t,NSUInteger level) {
    if (!t || !ps) return NO;
    MTLRenderPassDescriptor *rp=[MTLRenderPassDescriptor renderPassDescriptor];
    rp.tileWidth=16; rp.tileHeight=16;
    rp.colorAttachments[0].texture=t;
    rp.colorAttachments[0].level=level;
    rp.colorAttachments[0].loadAction=MTLLoadActionClear;
    rp.colorAttachments[0].storeAction=MTLStoreActionStore;
    id<MTLCommandQueue> q=[d newCommandQueue];
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLRenderCommandEncoder> enc=[cb renderCommandEncoderWithDescriptor:rp];
    if (!enc) return NO;
    [enc setRenderPipelineState:ps];
    [enc dispatchThreadsPerTile:MTLSizeMake(16,16,1)];
    [enc endEncoding];
    [cb commit]; [cb waitUntilCompleted];
    return cb.status==MTLCommandBufferStatusError && [cb.error.domain isEqualToString:MTLCommandBufferErrorDomain];
}

static void refusedAttachments(id<MTLDevice> d,id<MTLRenderPipelineState> ps) {
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
        width:64 height:32 mipmapped:NO];
    td.storageMode=MTLStorageModePrivate;
    td.usage=MTLTextureUsageRenderTarget|MTLTextureUsagePixelFormatView|MTLTextureUsageShaderWrite;
    id<MTLTexture> t=[d newTextureWithDescriptor:td];
    check(refuse(d,ps,[t newTextureViewWithPixelFormat:td.pixelFormat],0),"tile view refused by the command buffer");
    td.mipmapLevelCount=2;
    check(refuse(d,ps,[d newTextureWithDescriptor:td],1),"tile mip refused by the command buffer");
    td.mipmapLevelCount=1;
    td.pixelFormat=MTLPixelFormatRGBA8Unorm;
    check(refuse(d,ps,[d newTextureWithDescriptor:td],0),"tile format mismatch refused");
    td.pixelFormat=MTLPixelFormatBGRA8Unorm;
    td.usage=MTLTextureUsageRenderTarget;
    td.textureType=MTLTextureType2DMultisample;
    td.sampleCount=4;
    check(refuse(d,ps,[d newTextureWithDescriptor:td],0),"tile sample mismatch refused");
    td.textureType=MTLTextureType2D;
    td.sampleCount=1;
    td.storageMode=MTLStorageModeShared;
    NSDictionary *config=@{(__bridge id)kIOSurfaceWidth:@64,(__bridge id)kIOSurfaceHeight:@32,
        (__bridge id)kIOSurfaceBytesPerElement:@4,(__bridge id)kIOSurfaceBytesPerRow:@256,
        (__bridge id)kIOSurfacePixelFormat:@(0x42475241)};
    IOSurfaceRef surface=IOSurfaceCreate((__bridge CFDictionaryRef)config);
    id<MTLTexture> shared=surface ? [d newTextureWithDescriptor:td iosurface:surface plane:0] : nil;
    check(refuse(d,ps,shared,0),"tile IOSurface refused");
    if (surface) CFRelease(surface);
}

// Both encoders refer to one BGRA texture. Submit the consumer first.
// It waits for the producer's writes, then swaps the channels again.
static BOOL ordered(id<MTLDevice> d,id<MTLRenderPipelineState> ps) {
    enum { W=64,H=32 };
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
        width:W height:H mipmapped:NO];
    td.storageMode=MTLStorageModePrivate;
    td.usage=MTLTextureUsageRenderTarget;
    id<MTLTexture> t=[d newTextureWithDescriptor:td];
    id<MTLCommandQueue> queues[]={[d newCommandQueue],[d newCommandQueue]};
    id<MTLSharedEvent> gate=[d newSharedEvent];
    id<MTLBuffer> out=[d newBufferWithLength:W*H*4 options:MTLResourceStorageModeShared];
    if (!ps || !t || !gate || !out.contents || !queues[0] || !queues[1] || queues[0]==queues[1]) return NO;
    memset(out.contents,0xa5,W*H*4);
    id<MTLCommandBuffer> cmds[]={[queues[0] commandBuffer],[queues[1] commandBuffer]};
    for (unsigned i=0;i<2;i++) @autoreleasepool {
        MTLRenderPassDescriptor *rp=[MTLRenderPassDescriptor renderPassDescriptor];
        rp.tileWidth=16; rp.tileHeight=16;
        rp.colorAttachments[0].texture=t;
        rp.colorAttachments[0].loadAction=i ? MTLLoadActionLoad : MTLLoadActionClear;
        rp.colorAttachments[0].clearColor=MTLClearColorMake(1,0,0,1);
        rp.colorAttachments[0].storeAction=MTLStoreActionStore;
        if (i) [cmds[i] encodeWaitForEvent:gate value:1];
        id<MTLRenderCommandEncoder> enc=[cmds[i] renderCommandEncoderWithDescriptor:rp];
        if (!enc) return NO;
        [enc setRenderPipelineState:ps];
        [enc dispatchThreadsPerTile:MTLSizeMake(16,16,1)];
        [enc endEncoding];
        if (!i) [cmds[i] encodeSignalEvent:gate value:1];
    }
    id<MTLBlitCommandEncoder> b=[cmds[1] blitCommandEncoder];
    [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(W,H,1)
              toBuffer:out destinationOffset:0 destinationBytesPerRow:4*W destinationBytesPerImage:4*W*H];
    [b endEncoding];
    t=nil;
    // A synchronous compatibility wait at commit must not prevent an
    // application from submitting the producer on the very same thread.
    // Give the consumer a bounded head start. Always release the gate.
    id<MTLCommandBuffer> consumer=cmds[1];
    dispatch_semaphore_t returned=dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{ @autoreleasepool {
        [consumer commit];
        dispatch_semaphore_signal(returned);
    }});
    BOOL early=dispatch_semaphore_wait(returned,dispatch_time(DISPATCH_TIME_NOW,2*NSEC_PER_SEC))==0;
    BOOL held=consumer.status>=MTLCommandBufferStatusCommitted && consumer.status<MTLCommandBufferStatusCompleted &&
              gate.signaledValue==0;
    printf("consumer commit returned=%d pending=%d\n",early,held);
    [cmds[0] commit];
    if (!early && dispatch_semaphore_wait(returned,dispatch_time(DISPATCH_TIME_NOW,5*NSEC_PER_SEC))) _exit(75);
    for (int i=0;i<2;i++) {
        [cmds[i] waitUntilCompleted];
        if (cmds[i].status!=MTLCommandBufferStatusCompleted || cmds[i].error) return NO;
    }
    const uint32_t *p=out.contents;
    for (unsigned y=0;y<H;y++) for (unsigned x=0;x<W;x++)
        if (p[y*W+x]!=(0xffff0000u|((x^y)&1u)*255u)) return NO;
    check(early,"consumer commit returns before a later event signal");
    return held && gate.signaledValue==1;
}

int main(int argc,char **argv) { @autoreleasepool {
    if (argc!=2 || geteuid()==0 || NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
    setbuf(stdout,NULL);
    id<MTLDevice> d=provider(argv[1],NULL);
    if (!d || !singleProvider()) return problem("provider",nil);
    NSError *err=nil;
    id<MTLLibrary> lib=[d newLibraryWithSource:program options:nil error:&err];
    if (!lib) return problem("tile library",err);
    id<MTLFunction> f=[lib newFunctionWithName:@"recolor"];
    if (!f) return problem("tile function",nil);
    MTLTileRenderPipelineDescriptor *desc=[MTLTileRenderPipelineDescriptor new];
    desc.tileFunction=f;
    desc.threadgroupSizeMatchesTileSize=YES;
    desc.colorAttachments[0].pixelFormat=MTLPixelFormatRGBA8Unorm;
    BOOL enabled=!!getenv("NVMTL_TILE_SHADING");
    // The driver records the first eight pipeline builds per call site.
    // Run the four paired color combinations first to preserve every mask.
    if (enabled) check(mixed(d),"two attachments preserve 16384 pixels for all four channel masks");
    id<MTLRenderPipelineState> sync=[d newRenderPipelineStateWithTileDescriptor:desc options:0 reflection:nil error:&err];
    MTLTextureUsage writable=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead|MTLTextureUsageShaderWrite;
    MTLPixelFormat rgba=MTLPixelFormatRGBA8Unorm, bgra=MTLPixelFormatBGRA8Unorm;
    if (enabled && !sync) return problem("synchronous tile pipeline",err);
    if (enabled) check(pixels(d,sync,16,rgba,writable),"synchronous tile pipeline pixels");
    else check(!sync && err,"default tile refusal");
    dispatch_semaphore_t gate=dispatch_semaphore_create(0);
    __block id<MTLRenderPipelineState> built;
    __block NSError *error;
    __block BOOL onMain;
    [d newRenderPipelineStateWithTileDescriptor:desc options:0
        completionHandler:^(id<MTLRenderPipelineState> p,MTLRenderPipelineReflection *r,NSError *e){
            (void)r; built=p; error=e; onMain=NSThread.isMainThread;
            dispatch_semaphore_signal(gate);
        }];
    desc.rasterSampleCount=4;
    if (dispatch_semaphore_wait(gate,dispatch_time(DISPATCH_TIME_NOW,15*NSEC_PER_SEC))) return 75;
    check(!onMain,"tile completion off main");
    if (enabled) {
        check(built && !error,"asynchronous tile pipeline returned");
        if (built) check(pixels(d,built,16,rgba,writable) && pixels(d,built,32,rgba,writable),"asynchronous tile pipeline pixels");
        check(pixels(d,sync,16,rgba,MTLTextureUsageRenderTarget),"render-only RGBA attachment");
        desc.rasterSampleCount=1;
        desc.colorAttachments[0].pixelFormat=bgra;
        id<MTLRenderPipelineState> swap=[d newRenderPipelineStateWithTileDescriptor:desc options:0 reflection:nil error:&err];
        check(pixels(d,swap,16,bgra,writable),"writable BGRA attachment");
        check(pixels(d,swap,16,bgra,MTLTextureUsageRenderTarget),"render-only BGRA attachment");
        check(ordered(d,swap),"two queues preserve 2048 pixels after releasing the texture");
        refusedAttachments(d,swap);
    } else check(!built && error,"default asynchronous tile refusal");
    check(singleProvider(),"only one provider");
    return failed!=0;
}}
