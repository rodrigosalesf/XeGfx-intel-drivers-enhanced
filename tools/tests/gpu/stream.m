// SPDX-License-Identifier: BSD-2-Clause
// Scroll a window over a sparse RGBA atlas. Check every pixel, including old
// columns retained across a change of residency. Only mapped tiles are read.
#import "xe_provider.h"
#include <time.h>

enum { TILE=128, COLS=8, ROWS=8, W=COLS*TILE, H=ROWS*TILE,
       PAGE=TILE*TILE*4, STRIP=PAGE*ROWS, WARM=12, FRAMES=96 };

static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static BOOL complete(id<MTLCommandBuffer> cb) {
    if (!cb) return NO;
    dispatch_semaphore_t gate=dispatch_semaphore_create(0);
    [cb addCompletedHandler:^(id<MTLCommandBuffer> cmd){ (void)cmd; dispatch_semaphore_signal(gate); }];
    [cb commit];
    if (dispatch_semaphore_wait(gate,dispatch_time(DISPATCH_TIME_NOW,10*NSEC_PER_SEC))) _exit(75);
    return cb.status==MTLCommandBufferStatusCompleted && !cb.error;
}

static void column(id<MTLResourceStateCommandEncoder> e,id<MTLTexture> t,unsigned col,MTLSparseTextureMappingMode mode) {
    MTLRegion blocks[ROWS];
    NSUInteger zeros[ROWS]={0};
    for (unsigned y=0;y<ROWS;y++) blocks[y]=MTLRegionMake2D(col,y,1,1);
    [e updateTextureMappings:t mode:mode regions:blocks mipLevels:zeros slices:zeros numRegions:ROWS];
}

static void paint(uint32_t *dst,unsigned strip) {
    for (unsigned y=0;y<H;y++) for (unsigned x=0;x<TILE;x++)
        dst[y*TILE+x]=0xff000000u|((strip*53u+x)&255u)|(((strip*7u+y)&255u)<<8)|(((x^y^strip)&255u)<<16);
}

int main(int argc,char **argv) { @autoreleasepool {
    if (argc!=2 || geteuid()==0 || NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
    setbuf(stdout,NULL);
    id<MTLDevice> d=provider(argv[1],NULL);
    if (!d || !singleProvider()) return problem("provider",nil);
    NSError *error=nil;
    NSString *source=@"#include <metal_stdlib>\nusing namespace metal;\n"
        "kernel void viewport(texture2d<float,access::read> src [[texture(0)]],"
        " device uint *out [[buffer(0)]], constant uint &start [[buffer(1)]],"
        " uint2 gid [[thread_position_in_grid]]) {"
        " uint2 uv=uint2((gid.x+start)%src.get_width(),gid.y);"
        " uint4 c=uint4(src.read(uv)*255.0f+0.5f);"
        " out[gid.y*1024u+gid.x]=c.x|(c.y<<8)|(c.z<<16)|(c.w<<24); }";
    id<MTLLibrary> lib=[d newLibraryWithSource:source options:nil error:&error];
    if (!lib) return problem("stream library",error);
    id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"viewport"] error:&error];
    if (!ps) return problem("stream pipeline",error);
    MTLHeapDescriptor *hd=[MTLHeapDescriptor new];
    hd.type=MTLHeapTypeSparse; hd.sparsePageSize=MTLSparsePageSize64;
    hd.storageMode=MTLStorageModePrivate; hd.size=COLS*STRIP;
    id<MTLHeap> heap=[d newHeapWithDescriptor:hd];
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
        width:2*W height:H mipmapped:NO];
    td.storageMode=MTLStorageModePrivate; td.usage=MTLTextureUsageShaderRead;
    MTLSize tile=[d sparseTileSizeWithTextureType:MTLTextureType2D pixelFormat:td.pixelFormat sampleCount:1];
    id<MTLTexture> atlas=[heap newTextureWithDescriptor:td];
    id<MTLBuffer> in=[d newBufferWithLength:COLS*STRIP options:MTLResourceStorageModeShared];
    id<MTLBuffer> out=[d newBufferWithLength:4*W*H options:MTLResourceStorageModeShared];
    id<MTLCommandQueue> q=[d newCommandQueue];
    if (!q || !in.contents || !out.contents || !atlas.isSparse || heap.usedSize ||
        tile.width!=TILE || tile.height!=TILE || tile.depth!=1) return problem("stream resources",nil);
    uint32_t *columns=in.contents, *result=out.contents;
    puts("frame map_ns render_ns total_ns cpu_ns checked");
    for (unsigned frame=0;frame<FRAMES+WARM;frame++) @autoreleasepool {
        if ((frame%12)==0 && NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
        const unsigned next=frame+COLS-1;
        for (unsigned c=frame?next:0;c<=next;c++) paint(columns+(c%COLS)*(STRIP/4),c);
        const uint64_t cpu=clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID);
        const uint64_t begin=now();
        id<MTLCommandBuffer> m=[q commandBuffer];
        id<MTLResourceStateCommandEncoder> e=[m resourceStateCommandEncoder];
        if (!e) return problem("stream resource encoder",nil);
        if (frame) column(e,atlas,(frame-1)%(2*COLS),MTLSparseTextureMappingModeUnmap);
        for (unsigned c=frame?next:0;c<=next;c++) column(e,atlas,c%(2*COLS),MTLSparseTextureMappingModeMap);
        [e endEncoding];
        if (!complete(m) || heap.usedSize!=COLS*STRIP) return problem("window residency",m.error);
        const uint64_t mapped=now();
        id<MTLCommandBuffer> cb=[q commandBuffer];
        id<MTLBlitCommandEncoder> b=[cb blitCommandEncoder];
        if (!b) return problem("upload encoder",nil);
        for (unsigned c=frame?next:0;c<=next;c++)
            [b copyFromBuffer:in sourceOffset:(c%COLS)*STRIP sourceBytesPerRow:TILE*4 sourceBytesPerImage:STRIP
                   sourceSize:MTLSizeMake(TILE,H,1) toTexture:atlas destinationSlice:0 destinationLevel:0
            destinationOrigin:MTLOriginMake((c%(2*COLS))*TILE,0,0)];
        [b endEncoding];
        id<MTLComputeCommandEncoder> k=[cb computeCommandEncoder];
        uint32_t start=(frame%(COLS*2))*TILE;
        [k setComputePipelineState:ps];
        [k setTexture:atlas atIndex:0];
        [k setBuffer:out offset:0 atIndex:0];
        [k setBytes:&start length:sizeof start atIndex:1];
        [k dispatchThreadgroups:MTLSizeMake(W/16,H/8,1) threadsPerThreadgroup:MTLSizeMake(16,8,1)];
        [k endEncoding];
        if (!k || !complete(cb)) return problem("window rendering",cb.error);
        const uint64_t end=now(), cost=clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID)-cpu;
        for (unsigned y=0;y<H;y++) for (unsigned c=0;c<COLS;c++) {
            uint32_t *want=columns+((c+frame)%COLS)*(STRIP/4)+y*TILE;
            uint32_t *got=result+y*W+c*TILE;
            if (memcmp(got,want,TILE*4)) {
                fprintf(stderr,"bad frame=%u y=%u column=%u got=%08x want=%08x\n",frame,y,c,got[0],want[0]);
                return 3;
            }
        }
        if (frame>=WARM) printf("%u %llu %llu %llu %llu %u\n",frame-WARM,mapped-begin,end-mapped,end-begin,cost,W*H);
    }
    id<MTLCommandBuffer> end=[q commandBuffer];
    id<MTLResourceStateCommandEncoder> e=[end resourceStateCommandEncoder];
    for (unsigned i=0;i<COLS;i++) column(e,atlas,(WARM+FRAMES-1+i)%(COLS*2),MTLSparseTextureMappingModeUnmap);
    [e endEncoding];
    check(complete(end) && !heap.usedSize,"stream heap returned to zero");
    check(singleProvider(),"stream used one provider");
    return failed!=0;
}}
