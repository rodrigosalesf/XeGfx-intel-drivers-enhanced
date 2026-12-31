// SPDX-License-Identifier: BSD-2-Clause
// One private allocation. Never read or write an unbound region. Submit each
// mapping separately so the test cannot depend on eager resource encoding.
#import "xe_provider.h"

static BOOL finish(id<MTLCommandBuffer> cmd) {
    if (!cmd) return NO;
    dispatch_semaphore_t signal=dispatch_semaphore_create(0);
    [cmd addCompletedHandler:^(id<MTLCommandBuffer> b){ (void)b; dispatch_semaphore_signal(signal); }];
    [cmd commit];
    if (dispatch_semaphore_wait(signal,dispatch_time(DISPATCH_TIME_NOW,10*NSEC_PER_SEC))) _exit(75);
    return cmd.status==MTLCommandBufferStatusCompleted && !cmd.error;
}

static BOOL update(id<MTLCommandQueue> q,id<MTLTexture> tex,MTLRegion r,MTLSparseTextureMappingMode mode) {
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLResourceStateCommandEncoder> e=[cb resourceStateCommandEncoder];
    if (!e) return NO;
    [e updateTextureMapping:tex mode:mode region:r mipLevel:0 slice:0];
    [e endEncoding];
    return finish(cb);
}

static BOOL transfer(id<MTLDevice> d,id<MTLCommandQueue> q,id<MTLTexture> t,MTLRegion pixels,unsigned seed) {
    const NSUInteger bytes=pixels.size.width*4, stride=(bytes+255)&~255ul, capacity=stride*pixels.size.height;
    id<MTLBuffer> src=[d newBufferWithLength:capacity options:MTLResourceStorageModeShared];
    id<MTLBuffer> dst=[d newBufferWithLength:capacity options:MTLResourceStorageModeShared];
    if (!src.contents || !dst.contents) return NO;
    uint8_t *p=src.contents, *r=dst.contents;
    memset(r,0xa5,capacity);
    for (NSUInteger i=0;i<capacity;i++) p[i]=(uint8_t)(i*17u+i/stride+seed);
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLBlitCommandEncoder> b=[cb blitCommandEncoder];
    if (!b) return NO;
    [b copyFromBuffer:src sourceOffset:0 sourceBytesPerRow:stride sourceBytesPerImage:capacity
           sourceSize:pixels.size toTexture:t destinationSlice:0 destinationLevel:0 destinationOrigin:pixels.origin];
    [b endEncoding];
    if (!finish(cb)) return NO;
    cb=[q commandBuffer];
    b=[cb blitCommandEncoder];
    if (!b) return NO;
    [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:pixels.origin sourceSize:pixels.size
               toBuffer:dst destinationOffset:0 destinationBytesPerRow:stride destinationBytesPerImage:capacity];
    [b endEncoding];
    if (!finish(cb)) return NO;
    unsigned bad=0,padding=0;
    for (NSUInteger i=0;i<capacity;i++) {
        if (i%stride<bytes) bad+=p[i]!=r[i];
        else padding+=r[i]!=0xa5;
    }
    printf("visible_bytes=%lu incorrect=%u changed_padding=%u\n",
           (unsigned long)(bytes*pixels.size.height),bad,padding);
    return !bad && !padding;
}

int main(int argc,char **argv) { @autoreleasepool {
    if (argc!=2 || geteuid()==0) return 64;
    if (NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
    setbuf(stdout,NULL);
    id<MTLDevice> d=provider(argv[1],NULL);
    if (!d || !singleProvider()) return problem("provider identity",nil);
    NSError *error=nil;
    NSString *src=@"#include <metal_stdlib>\nusing namespace metal;\n"
        "kernel void init_words(device uint *dst [[buffer(0)]], uint i [[thread_position_in_grid]])"
        "{ dst[i]=i+1u; }";
    id<MTLLibrary> lib=[d newLibraryWithSource:src options:nil error:&error];
    if (!lib || ![d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"init_words"] error:&error])
        return problem("compute pipeline",error);
    const NSUInteger page=65536;
    MTLHeapDescriptor *hd=[MTLHeapDescriptor new];
    hd.type=MTLHeapTypeSparse;
    hd.storageMode=MTLStorageModePrivate;
    hd.sparsePageSize=MTLSparsePageSize64;
    hd.size=4*page;
    id<MTLHeap> h=[d newHeapWithDescriptor:hd];
    if (!getenv("NVMTL_SPARSE_TEXTURES")) {
        check(h==nil,"default sparse heap refusal");
        return failed!=0;
    }
    if (!h || h.type!=MTLHeapTypeSparse || h.usedSize) return problem("empty sparse heap",nil);
    MTLPixelFormat fmt=MTLPixelFormatRGBA8Unorm;
    MTLSize tile=[d sparseTileSizeWithTextureType:MTLTextureType2D pixelFormat:fmt sampleCount:1];
    printf("tile=%lux%lux%lu\n",(unsigned long)tile.width,(unsigned long)tile.height,(unsigned long)tile.depth);
    if (tile.width<16 || tile.height<16 || tile.width>1024 || tile.height>1024 ||
        tile.depth!=1 || tile.width*tile.height*4!=page || d.sparseTileSizeInBytes!=page)
        return problem("unsupported tile geometry",nil);
    const NSUInteger w=tile.width,hgt=tile.height;
    BOOL convert=[d respondsToSelector:@selector(convertSparsePixelRegions:toTileRegions:withTileSize:alignmentMode:numRegions:)] &&
        [d respondsToSelector:@selector(convertSparseTileRegions:toPixelRegions:withTileSize:numRegions:)];
    check(convert,"Metal pixel and tile conversions present");
    if (convert) {
        MTLRegion pixels[2]={MTLRegionMake2D(1,1,3*w,3*hgt), MTLRegionMake2D(w,0,w,hgt)};
        MTLRegion tiles[2]={};
        [d convertSparsePixelRegions:pixels toTileRegions:tiles withTileSize:tile
                        alignmentMode:MTLSparseTextureRegionAlignmentModeOutward numRegions:2];
        check(!tiles[0].origin.x && !tiles[0].origin.y && tiles[0].size.width==4 && tiles[0].size.height==4 &&
              tiles[1].origin.x==1 && tiles[1].size.width==1 && tiles[1].size.depth==1,"outward tile cover");
        [d convertSparsePixelRegions:pixels toTileRegions:tiles withTileSize:tile
                        alignmentMode:MTLSparseTextureRegionAlignmentModeInward numRegions:2];
        MTLRegion back[2]={};
        [d convertSparseTileRegions:tiles toPixelRegions:back withTileSize:tile numRegions:2];
        check(back[0].origin.x==w && back[0].origin.y==hgt && back[0].size.width==2*w &&
              back[0].size.height==2*hgt && back[1].origin.x==w && back[1].size.width==w,"inward cover to pixels");
    }
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt
        width:3*w-7 height:2*hgt-3 mipmapped:NO];
    td.storageMode=MTLStorageModePrivate;
    td.usage=MTLTextureUsageShaderRead;
    id<MTLTexture> t=[h newTextureWithDescriptor:td];
    if (!t || !t.firstMipmapInTail || h.usedSize) return problem("sparse texture without tail",nil);
    check(t.isSparse && t.heap==h,"texture identifies its backing heap");
    id<MTLCommandQueue> q=[d newCommandQueue];
    MTLRegion r=MTLRegionMake2D(1,0,1,1);
    if (!update(q,t,r,MTLSparseTextureMappingModeMap) || h.usedSize!=page)
        return problem("one tile at a nonzero origin",nil);
    check(update(q,t,r,MTLSparseTextureMappingModeMap) && h.usedSize==page,"duplicate mapping reuses the page");
    if (failed) return 1;
    check(transfer(d,q,t,MTLRegionMake2D(w,0,w,hgt),17),"round trip on an interior tile");
    check(update(q,t,r,MTLSparseTextureMappingModeUnmap) && !h.usedSize,"unbind returns the page");
    if (failed) return 1;
    r=MTLRegionMake2D(1,0,2,2);
    if (!update(q,t,r,MTLSparseTextureMappingModeMap) || h.usedSize!=4*page)
        return problem("four tiles clipped at the texture edges",nil);
    check(transfer(d,q,t,MTLRegionMake2D(w,0,2*w-7,2*hgt-3),93),"round trip on clipped edges");
    check(update(q,t,r,MTLSparseTextureMappingModeUnmap) && !h.usedSize,"four pages returned");
    check(singleProvider(),"only the selected provider ran");
    return failed!=0;
}}
