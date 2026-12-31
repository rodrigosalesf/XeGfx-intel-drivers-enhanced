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

static BOOL update_at(id<MTLCommandQueue> q,id<MTLTexture> tex,MTLRegion r,MTLSparseTextureMappingMode mode,
                      NSUInteger level,NSUInteger slice,BOOL reject) {
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLResourceStateCommandEncoder> e=[cb resourceStateCommandEncoder];
    if (!e) return NO;
    [e updateTextureMapping:tex mode:mode region:r mipLevel:level slice:slice];
    [e endEncoding];
    const BOOL ok=finish(cb);
    return reject ? !ok && cb.status==MTLCommandBufferStatusError && cb.error!=nil : ok;
}

static BOOL update(id<MTLCommandQueue> q,id<MTLTexture> tex,MTLRegion r,MTLSparseTextureMappingMode mode) {
    return update_at(q,tex,r,mode,0,0,NO);
}

static BOOL transfer_at(id<MTLDevice> d,id<MTLCommandQueue> q,id<MTLTexture> t,MTLRegion pixels,
                        unsigned seed,NSUInteger level,NSUInteger slice,BOOL write) {
    const NSUInteger bytes=pixels.size.width*4, stride=(bytes+255)&~255ul, capacity=stride*pixels.size.height;
    id<MTLBuffer> src=[d newBufferWithLength:capacity options:MTLResourceStorageModeShared];
    id<MTLBuffer> dst=[d newBufferWithLength:capacity options:MTLResourceStorageModeShared];
    if (!src.contents || !dst.contents) return NO;
    uint8_t *p=src.contents, *r=dst.contents;
    memset(r,0xa5,capacity);
    for (NSUInteger i=0;i<capacity;i++) p[i]=(uint8_t)(i*17u+i/stride+seed);
    if (write) {
        id<MTLCommandBuffer> cb=[q commandBuffer];
        id<MTLBlitCommandEncoder> b=[cb blitCommandEncoder];
        if (!b) return NO;
        [b copyFromBuffer:src sourceOffset:0 sourceBytesPerRow:stride sourceBytesPerImage:capacity
               sourceSize:pixels.size toTexture:t destinationSlice:slice destinationLevel:level destinationOrigin:pixels.origin];
        [b endEncoding];
        if (!finish(cb)) return NO;
    }
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLBlitCommandEncoder> b=[cb blitCommandEncoder];
    if (!b) return NO;
    [b copyFromTexture:t sourceSlice:slice sourceLevel:level sourceOrigin:pixels.origin sourceSize:pixels.size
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

static BOOL transfer(id<MTLDevice> d,id<MTLCommandQueue> q,id<MTLTexture> t,MTLRegion pixels,unsigned seed) {
    return transfer_at(d,q,t,pixels,seed,0,0,YES);
}

static BOOL arrays(id<MTLDevice> d,id<MTLCommandQueue> q,id<MTLHeap> h,MTLSize tile,NSUInteger page) {
    const MTLRegion block=MTLRegionMake2D(0,0,1,1);
    const MTLRegion pixels=MTLRegionMake2D(0,0,tile.width,tile.height);
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
        width:4*tile.width height:4*tile.height mipmapped:NO];
    td.storageMode=MTLStorageModePrivate;
    td.textureType=MTLTextureType2DArray;
    td.arrayLength=2;
    td.usage=MTLTextureUsageShaderRead;
    const MTLSparseTextureMappingMode map=MTLSparseTextureMappingModeMap,unmap=MTLSparseTextureMappingModeUnmap;
    @autoreleasepool {
        id<MTLTexture> t=[h newTextureWithDescriptor:td];
        if (!t || !t.isSparse || t.arrayLength!=2 || h.usedSize) return NO;
        if (!update_at(q,t,block,map,0,1,NO) || h.usedSize!=page) return NO;
        check(transfer_at(d,q,t,pixels,0x37,0,1,YES),"only slice 1 mapped");
        if (failed || !update_at(q,t,block,map,0,0,NO) || h.usedSize!=2*page) return NO;
        check(transfer_at(d,q,t,pixels,0xe1,0,0,YES) &&
              transfer_at(d,q,t,pixels,0x37,0,1,NO),"distinct patterns at the same coordinates");
        check(update_at(q,t,block,map,0,2,YES) && h.usedSize==2*page,"invalid slice rejected without allocation");
        if (failed || !update_at(q,t,block,unmap,0,0,NO) || h.usedSize!=page) return NO;
        check(transfer_at(d,q,t,pixels,0x37,0,1,NO),"slice 1 survives unmapping slice 0");
        if (failed || !update_at(q,t,block,unmap,0,1,NO) || h.usedSize) return NO;
    }
    if (tile.width!=128 || tile.height!=128) return NO;
    td.mipmapLevelCount=10; // 512 through 1
    id<MTLTexture> m=[h newTextureWithDescriptor:td];
    if (!m) { puts("missing array with packed mips"); return NO; }
    printf("levels=%lu first_tail=%lu tail_bytes=%lu heap_bytes=%lu\n",(unsigned long)m.mipmapLevelCount,
           (unsigned long)m.firstMipmapInTail,(unsigned long)m.tailSizeInBytes,(unsigned long)h.usedSize);
    if (m.mipmapLevelCount!=10 || !m.firstMipmapInTail || m.firstMipmapInTail>=10 ||
        m.tailSizeInBytes!=page || h.usedSize) return NO;
    const NSUInteger first=m.firstMipmapInTail, width=td.width>>first;
    const MTLRegion last=MTLRegionMake2D(0,0,1,1), top=MTLRegionMake2D(0,0,width,width);
    if (!update_at(q,m,block,map,first,1,NO) || h.usedSize!=page ||
        !update_at(q,m,block,map,first,1,NO) || h.usedSize!=page ||
        !transfer_at(d,q,m,top,0x42,first,1,YES)) return NO;
    check(update_at(q,m,block,map,first,0,NO) && h.usedSize==2*page,"two on-demand tails with one page each");
    if (failed) return NO;
    if (!transfer_at(d,q,m,last,0x18,9,0,YES) || !transfer_at(d,q,m,last,0x97,9,1,YES) ||
        !transfer_at(d,q,m,last,0x18,9,0,NO)) return NO;
    check(update_at(q,m,block,unmap,9,0,YES) && h.usedSize==2*page &&
          transfer_at(d,q,m,top,0x42,first,1,NO),"only the first mip in a tail controls its residency");
    if (failed || !update_at(q,m,block,map,0,0,NO) || h.usedSize!=3*page) return NO;
    check(transfer_at(d,q,m,pixels,0x82,0,0,YES) && transfer_at(d,q,m,last,0x97,9,1,NO),
          "page zero and both packed tails retain independent colors");
    if (!update_at(q,m,block,unmap,0,0,NO) || h.usedSize!=2*page ||
        !update_at(q,m,block,unmap,first,0,NO) || h.usedSize!=page) return NO;
    check(transfer_at(d,q,m,last,0x97,9,1,NO),"slice 1 tail survives unmapping slice 0");
    if (failed || !update_at(q,m,block,unmap,first,1,NO) || h.usedSize) return NO;
    // Insufficient space must not displace a previously mapped layer.
    const MTLRegion line=MTLRegionMake2D(0,0,3,1);
    if (!update_at(q,m,line,map,0,0,NO) || !update_at(q,m,block,map,first,0,NO) ||
        h.usedSize!=4*page || !transfer_at(d,q,m,last,0x73,9,0,YES)) return NO;
    check(update_at(q,m,block,map,first,1,YES) && h.usedSize==4*page &&
          transfer_at(d,q,m,last,0x73,9,0,NO),"full heap preserves the resident tail");
    if (!update_at(q,m,line,unmap,0,0,NO) || !update_at(q,m,block,unmap,first,0,NO) || h.usedSize) return NO;
    return !failed;
}

// The private list has a nonzero byte offset. Its count and all entries are
// produced by the GPU in the same command buffer as their first use.
static BOOL private_list(id<MTLDevice> d,id<MTLCommandQueue> q,id<MTLTexture> t,id<MTLHeap> h,NSUInteger page) {
    struct { uint32_t n; MTLMapIndirectArguments a[3]; } data={
        3,{{1,0,0,1,1,1,0,0},{0,0,0,1,1,1,0,0},{1,0,0,1,1,1,0,0}}
    };
    const NSUInteger offset=4;
    id<MTLBuffer> from=[d newBufferWithBytes:&data length:sizeof data options:MTLResourceStorageModeShared];
    id<MTLBuffer> to=[d newBufferWithLength:offset+sizeof data options:MTLResourceStorageModePrivate];
    if (!from || !to || to.storageMode!=MTLStorageModePrivate) return NO;
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLBlitCommandEncoder> b=[cb blitCommandEncoder];
    [b copyFromBuffer:from sourceOffset:0 toBuffer:to destinationOffset:offset size:sizeof data];
    [b endEncoding];
    id<MTLResourceStateCommandEncoder> e=[cb resourceStateCommandEncoder];
    [e updateTextureMapping:t mode:MTLSparseTextureMappingModeMap indirectBuffer:to indirectBufferOffset:offset];
    [e endEncoding];
    check(finish(cb) && h.usedSize==2*page,"private GPU list at offset, duplicate tile charged once");
    if (failed) return NO;
    MTLSize sz=[d sparseTileSizeWithTextureType:MTLTextureType2D pixelFormat:t.pixelFormat sampleCount:1];
    MTLRegion left=MTLRegionMake2D(0,0,sz.width,sz.height);
    MTLRegion right=MTLRegionMake2D(sz.width,0,sz.width,sz.height);
    check(transfer(d,q,t,left,29) && transfer(d,q,t,right,92) &&
          transfer_at(d,q,t,left,29,0,0,NO),"private mappings address independent pages");
    cb=[q commandBuffer];
    e=[cb resourceStateCommandEncoder];
    [e updateTextureMapping:t mode:MTLSparseTextureMappingModeUnmap indirectBuffer:to indirectBufferOffset:offset];
    [e endEncoding];
    check(finish(cb) && !h.usedSize,"private list unmaps once per distinct tile");
    if (failed) return NO;
    // Keep three valid entries in the buffer but advertise four. Do not issue
    // any bind when the list itself is truncated.
    ((uint32_t *)from.contents)[0]=4;
    cb=[q commandBuffer];
    b=[cb blitCommandEncoder];
    [b copyFromBuffer:from sourceOffset:0 toBuffer:to destinationOffset:offset size:4];
    [b endEncoding];
    e=[cb resourceStateCommandEncoder];
    [e updateTextureMapping:t mode:MTLSparseTextureMappingModeMap indirectBuffer:to indirectBufferOffset:offset];
    [e endEncoding];
    check(!finish(cb) && cb.status==MTLCommandBufferStatusError && cb.error && !h.usedSize,
          "truncated private list refused before mapping");
    if (failed) return NO;
    const uint32_t count=4097;
    const NSUInteger bytes=4+count*sizeof(MTLMapIndirectArguments);
    from=[d newBufferWithLength:bytes options:MTLResourceStorageModeShared];
    to=[d newBufferWithLength:bytes options:MTLResourceStorageModePrivate];
    if (!from.contents || !to) return NO;
    memcpy(from.contents,&count,4);
    MTLMapIndirectArguments *items=(MTLMapIndirectArguments *)((uint8_t *)from.contents+4);
    for (uint32_t i=0;i<count;++i) items[i]=data.a[i==count-1];
    cb=[q commandBuffer];
    b=[cb blitCommandEncoder];
    [b copyFromBuffer:from sourceOffset:0 toBuffer:to destinationOffset:0 size:bytes];
    [b endEncoding];
    e=[cb resourceStateCommandEncoder];
    [e updateTextureMapping:t mode:MTLSparseTextureMappingModeMap indirectBuffer:to indirectBufferOffset:0];
    [e endEncoding];
    check(finish(cb) && h.usedSize==2*page && update(q,t,MTLRegionMake2D(0,0,2,1),MTLSparseTextureMappingModeUnmap)
          && !h.usedSize,"private list crosses the 4096-entry staging boundary");
    return !failed;
}

static BOOL ordering(id<MTLDevice> d,id<MTLCommandQueue> q,id<MTLTexture> t,id<MTLHeap> h,NSUInteger page) {
    const MTLRegion tile=MTLRegionMake2D(1,0,1,1);
    @autoreleasepool {
        id<MTLCommandBuffer> dropped=[q commandBuffer];
        id<MTLResourceStateCommandEncoder> e=[dropped resourceStateCommandEncoder];
        if (!e) return NO;
        [e updateTextureMapping:t mode:MTLSparseTextureMappingModeMap region:tile mipLevel:0 slice:0];
        [e endEncoding];
        check(!h.usedSize,"recording a mapping has no effect before commit");
    }
    check(!h.usedSize,"abandoned mapping never allocates");
    if (failed) return NO;

    // An unsignalled wait must delay the mapping. A signal encoded after it
    // cannot publish a partially executed mapping to the next consumer.
    id<MTLSharedEvent> gate=[d newSharedEvent];
    id<MTLCommandBuffer> cb=[q commandBuffer];
    [cb encodeWaitForEvent:gate value:1];
    id<MTLResourceStateCommandEncoder> e=[cb resourceStateCommandEncoder];
    if (!cb || !gate || !e) return NO;
    [e updateTextureMapping:t mode:MTLSparseTextureMappingModeMap region:tile mipLevel:0 slice:0];
    [e endEncoding];
    [cb encodeSignalEvent:gate value:2];
    dispatch_semaphore_t done=dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
        [cb commit];
        [cb waitUntilCompleted];
        dispatch_semaphore_signal(done);
    });
    for (int i=0;i<1000 && cb.status<MTLCommandBufferStatusCommitted;i++) usleep(1000);
    usleep(20000);
    BOOL waited=cb.status>=MTLCommandBufferStatusCommitted && cb.status<MTLCommandBufferStatusCompleted &&
                !h.usedSize && !gate.signaledValue;
    gate.signaledValue=1;
    if (dispatch_semaphore_wait(done,dispatch_time(DISPATCH_TIME_NOW,10*NSEC_PER_SEC))) _exit(75);
    check(waited && cb.status==MTLCommandBufferStatusCompleted && gate.signaledValue==2 && h.usedSize==page,
          "wait, bind and signal obey queue order");
    if (failed || !update(q,t,tile,MTLSparseTextureMappingModeUnmap) || h.usedSize) return NO;

    // The indirect count starts at zero. A GPU blit supplies it and the
    // arguments after encoding. A CPU read at encoding time cannot pass.
    struct { uint32_t n; MTLMapIndirectArguments entry; } data={1,{1,0,0,1,1,1,0,0}};
    id<MTLBuffer> from=[d newBufferWithBytes:&data length:sizeof data options:MTLResourceStorageModeShared];
    id<MTLBuffer> to=[d newBufferWithLength:sizeof data options:MTLResourceStorageModeShared];
    if (!from || !to.contents) return NO;
    memset(to.contents,0,sizeof data);
    cb=[q commandBuffer];
    id<MTLBlitCommandEncoder> b=[cb blitCommandEncoder];
    [b copyFromBuffer:from sourceOffset:0 toBuffer:to destinationOffset:0 size:sizeof data];
    [b endEncoding];
    e=[cb resourceStateCommandEncoder];
    [e updateTextureMapping:t mode:MTLSparseTextureMappingModeMap indirectBuffer:to indirectBufferOffset:0];
    [e endEncoding];
    check(finish(cb) && h.usedSize==page && !memcmp(to.contents,&data,sizeof data),
          "GPU-written mapping arguments read after the blit");
    if (failed || !update(q,t,tile,MTLSparseTextureMappingModeUnmap) || h.usedSize) return NO;

    cb=[q commandBuffer];
    e=[cb resourceStateCommandEncoder];
    [e updateTextureMapping:t mode:MTLSparseTextureMappingModeMap region:MTLRegionMake2D(0,0,3,2) mipLevel:0 slice:0];
    [e endEncoding];
    check(!finish(cb) && cb.status==MTLCommandBufferStatusError && cb.error && !h.usedSize,
          "over-budget region reports failure without partial binding");

    // Intersecting rectangles may not produce overlapping binds in Vulkan.
    MTLRegion overlap[]={MTLRegionMake2D(0,0,2,1),MTLRegionMake2D(1,0,2,1)};
    NSUInteger same[]={0,0};
    for (unsigned bind=0;bind<2;++bind) {
        cb=[q commandBuffer];
        e=[cb resourceStateCommandEncoder];
        [e updateTextureMappings:t mode:bind ? MTLSparseTextureMappingModeUnmap : MTLSparseTextureMappingModeMap
                         regions:overlap mipLevels:same slices:same numRegions:2];
        [e endEncoding];
        check(finish(cb) && h.usedSize==(bind ? 0 : 3*page),"overlapping rectangles count each clipped tile once");
        if (failed) return NO;
    }

    // On refusal, earlier valid regions stay bound and the suffix is skipped.
    // One rectangle spans two tiles. The second would exceed the four-page heap.
    MTLRegion prefix[3]={MTLRegionMake2D(0,0,2,1),MTLRegionMake2D(0,1,3,1),MTLRegionMake2D(2,0,1,1)};
    NSUInteger zeros[3]={0};
    for (int invalid=0;invalid<2;invalid++) {
        if (invalid) prefix[1].origin.y=2;
        cb=[q commandBuffer];
        e=[cb resourceStateCommandEncoder];
        [e updateTextureMappings:t mode:MTLSparseTextureMappingModeMap regions:prefix mipLevels:zeros slices:zeros numRegions:3];
        [e endEncoding];
        check(!finish(cb) && cb.status==MTLCommandBufferStatusError && cb.error && h.usedSize==2*page &&
              update(q,t,prefix[0],MTLSparseTextureMappingModeUnmap) && !h.usedSize,
              invalid ? "invalid region preserves only valid prefix" : "over-budget batch preserves only valid prefix");
        if (failed) return NO;
    }

    MTLRegion regions[2]={tile,MTLRegionMake2D(2,1,1,1)};
    NSUInteger levels[2]={0,0}, slices[2]={0,0};
    cb=[q commandBuffer];
    e=[cb resourceStateCommandEncoder];
    [e updateTextureMappings:t mode:MTLSparseTextureMappingModeMap regions:regions mipLevels:levels slices:slices numRegions:2];
    [e endEncoding];
    regions[1]=tile; levels[0]=31; slices[1]=7;
    check(!h.usedSize && finish(cb) && h.usedSize==2*page,"batched updates captured by value");
    check(update(q,t,MTLRegionMake2D(0,0,3,2),MTLSparseTextureMappingModeUnmap) && !h.usedSize,
          "release all remaining mappings");
    return !failed;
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
    if (!private_list(d,q,t,h,page)) return 1;
    if (!ordering(d,q,t,h,page)) return 1;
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
    if (failed) return 1;
    @autoreleasepool { check(arrays(d,q,h,tile,page),"array slices and packed levels"); }
    check(singleProvider(),"only the selected provider ran");
    return failed!=0;
}}
