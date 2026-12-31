// SPDX-License-Identifier: BSD-2-Clause
// A clear must reach a Metal imageblock read, then the rewritten compute
// kernel must update the same attachment before the readback.
#import "xe_provider.h"

static NSString *const program=@"#include <metal_stdlib>\nusing namespace metal;\n"
    "struct Pixel { half4 rgba [[color(0)]]; };\n"
    "kernel void recolor(imageblock<Pixel,imageblock_layout_implicit> data,"
    " ushort2 xy [[thread_position_in_threadgroup]]) {"
    " Pixel p=data.read(xy);"
    " p.rgba=half4(p.rgba.g,p.rgba.r,half((xy.x^xy.y)&1),p.rgba.a);"
    " data.write(p,xy); }\n";

static BOOL pixels(id<MTLDevice> d,id<MTLRenderPipelineState> ps,NSUInteger tile) {
    enum { W=64, H=32 };
    id<MTLCommandQueue> q=[d newCommandQueue];
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
        width:W height:H mipmapped:NO];
    td.storageMode=MTLStorageModePrivate;
    td.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead|MTLTextureUsageShaderWrite;
    id<MTLTexture> t=[d newTextureWithDescriptor:td];
    id<MTLBuffer> out=[d newBufferWithLength:W*H*4 options:MTLResourceStorageModeShared];
    if (!ps || !t || !q || !out.contents) return NO;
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
        for (unsigned y=0;y<H;++y) for (unsigned x=0;x<W;++x)
            bad+=p[y*W+x]!=((step ? 0xff0000ffu : 0xff00ff00u) | (((x^y)&1u) ? 0xff0000u : 0));
        printf("tile=%lu step=%u pixels=%u wrong=%u first=%08x second=%08x\n",(unsigned long)tile,step,W*H,bad,p[0],p[1]);
        if (bad) return NO;
    }
    return YES;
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
    id<MTLRenderPipelineState> sync=[d newRenderPipelineStateWithTileDescriptor:desc options:0 reflection:nil error:&err];
    BOOL enabled=!!getenv("NVMTL_TILE_SHADING");
    if (enabled && !sync) return problem("synchronous tile pipeline",err);
    if (enabled) check(pixels(d,sync,16),"synchronous tile pipeline pixels");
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
        if (built) check(pixels(d,built,16) && pixels(d,built,32),"asynchronous tile pipeline pixels");
    } else check(!built && error,"default asynchronous tile refusal");
    check(singleProvider(),"only one provider");
    return failed!=0;
}}
