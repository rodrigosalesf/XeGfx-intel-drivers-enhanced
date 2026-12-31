// SPDX-License-Identifier: BSD-2-Clause
// Measure one private BGRA tile pass from encoding to completion.
// Copy and validate every pixel separately, outside the timed interval.
#import "xe_provider.h"
#include <time.h>

enum { W=1280, H=720, TILE=16, WARM=8, FRAMES=96 };
static NSString *const source=@"#include <metal_stdlib>\nusing namespace metal;\n"
    "struct Pixel { half4 c [[color(0)]]; };\n"
    "kernel void filterTile(imageblock<Pixel,imageblock_layout_implicit> data,"
    " ushort2 xy [[thread_position_in_threadgroup]]) {"
    " Pixel p=data.read(xy);"
    " p.c=half4(p.c.g,((xy.x^xy.y)&1) ? p.c.b : p.c.r,p.c.r,p.c.a);"
    " data.write(p,xy); }\n";

static BOOL complete(id<MTLCommandBuffer> cb) {
    if (!cb) return NO;
    [cb commit];
    [cb waitUntilCompleted];
    return cb.status==MTLCommandBufferStatusCompleted && !cb.error;
}

int main(int argc,char **argv) { @autoreleasepool {
    if (argc!=2 || geteuid()==0 || NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
    setbuf(stdout,NULL);
    id<MTLDevice> d=provider(argv[1],NULL);
    if (!d || !singleProvider()) return problem("tile provider",nil);
    NSError *err=nil;
    id<MTLLibrary> library=[d newLibraryWithSource:source options:nil error:&err];
    if (!library) return problem("tile library",err);
    MTLTileRenderPipelineDescriptor *pipe=[MTLTileRenderPipelineDescriptor new];
    pipe.tileFunction=[library newFunctionWithName:@"filterTile"];
    pipe.threadgroupSizeMatchesTileSize=YES;
    pipe.colorAttachments[0].pixelFormat=MTLPixelFormatBGRA8Unorm;
    id<MTLRenderPipelineState> ps=[d newRenderPipelineStateWithTileDescriptor:pipe options:0 reflection:nil error:&err];
    if (!ps) return problem("tile pipeline",err);
    id<MTLCommandQueue> q=[d newCommandQueue];
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
        width:W height:H mipmapped:NO];
    td.storageMode=MTLStorageModePrivate;
    td.usage=MTLTextureUsageRenderTarget;
    id<MTLTexture> t=[d newTextureWithDescriptor:td];
    id<MTLBuffer> read=[d newBufferWithLength:W*H*4 options:MTLResourceStorageModeShared];
    if (!q || !t || t.usage!=td.usage || !read.contents) return problem("tile allocations",nil);
    MTLRenderPassDescriptor *rp=[MTLRenderPassDescriptor renderPassDescriptor];
    rp.tileWidth=rp.tileHeight=TILE;
    rp.colorAttachments[0].texture=t;
    rp.colorAttachments[0].loadAction=MTLLoadActionClear;
    rp.colorAttachments[0].storeAction=MTLStoreActionStore;
    printf("frame encode_ns submit_ns total_ns cpu_ns checked\n");
    for (unsigned frame=0;frame<WARM+FRAMES;frame++) @autoreleasepool {
        if (NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
        unsigned r=(37+7*frame)&255, g=(109+5*frame)&255, b=(173+3*frame)&255, a=255-frame;
        rp.colorAttachments[0].clearColor=MTLClearColorMake(r/255.,g/255.,b/255.,a/255.);
        // Sample allocation deltas in the warmup only. currentAllocatedSize
        // is the provider's live resource accounting, not process RSS.
        NSUInteger before=frame<WARM ? d.currentAllocatedSize : 0;
        const uint64_t cpu=clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID);
        const uint64_t start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        id<MTLCommandBuffer> cb=[q commandBuffer];
        id<MTLRenderCommandEncoder> e=[cb renderCommandEncoderWithDescriptor:rp];
        if (!e) return problem("tile encoder",nil);
        [e setRenderPipelineState:ps];
        [e dispatchThreadsPerTile:MTLSizeMake(TILE,TILE,1)];
        [e endEncoding];
        const uint64_t encoded=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if (frame<WARM) fprintf(stderr,"tile bytes %u %lu %lu\n",frame,
                                (unsigned long)before,(unsigned long)d.currentAllocatedSize);
        if (!complete(cb)) return problem("tile pass",cb.error);
        const uint64_t end=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        const uint64_t spent=clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID)-cpu;
        id<MTLCommandBuffer> copy=[q commandBuffer];
        id<MTLBlitCommandEncoder> blit=[copy blitCommandEncoder];
        if (!blit) return problem("tile blit",nil);
        [blit copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                   sourceSize:MTLSizeMake(W,H,1) toBuffer:read destinationOffset:0
          destinationBytesPerRow:4*W destinationBytesPerImage:4*W*H];
        [blit endEncoding];
        if (!complete(copy)) return problem("tile readback",copy.error);
        const uint32_t *p=read.contents;
        for (unsigned y=0;y<H;y++) for (unsigned x=0;x<W;x++) {
            uint32_t expected=r|((((x^y)&1)?b:r)<<8)|(g<<16)|(a<<24);
            if (p[y*W+x]!=expected) {
                fprintf(stderr,"frame %u (%u,%u) got %08x expected %08x\n",frame,x,y,p[y*W+x],expected);
                return 1;
            }
        }
        if (frame>=WARM)
            printf("%u %llu %llu %llu %llu %u\n",frame-WARM,encoded-start,end-encoded,end-start,spent,W*H);
    }
    check(singleProvider(),"tile stream used one provider");
    return failed!=0;
}}
