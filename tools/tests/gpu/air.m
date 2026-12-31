// SPDX-License-Identifier: BSD-2-Clause
// Exercise the AIR translator and the selected ANV backend through Metal.
#include "xe_provider.h"
enum { Width=32, Groups=3, Threads=Width*Groups, Fields=13 };

static NSString *const program=
    @"#include <metal_stdlib>\nusing namespace metal;\n"
    @"constant uint shiftValue [[function_constant(7)]];\n"
    @"kernel void collect(device uint *o [[buffer(0)]], device atomic_uint *bins [[buffer(1)]],"
    @" uint x [[thread_position_in_grid]], uint lane [[thread_index_in_simdgroup]],"
    @" uint width [[threads_per_simdgroup]]) {"
    @" uint v=shiftValue+3u*x; uint i=x*13u;"
    @" o[i]=width; o[i+1]=lane; o[i+2]=v;"
    @" o[i+3]=simd_shuffle(v,ushort(31u-lane));"
    @" o[i+4]=simd_shuffle_xor(v,ushort(4));"
    @" o[i+5]=simd_sum(v); o[i+6]=simd_broadcast(v,ushort(6));"
    @" o[i+7]=simd_prefix_exclusive_sum(v); o[i+8]=simd_prefix_inclusive_sum(v);"
    @" o[i+9]=quad_shuffle(v,ushort((lane+1u)%4u));"
    @" o[i+10]=quad_sum(v); o[i+11]=simd_min(v); o[i+12]=simd_max(v);"
    @" atomic_fetch_add_explicit(bins+(x%5u),v,memory_order_relaxed); }\n";

static NSString *const atomicProgram=
    @"#include <metal_stdlib>\nusing namespace metal;\n"
    @"kernel void histogram(texture2d<uint,access::read_write> hist [[texture(0)]],"
    @" device uint *tickets [[buffer(0)]],uint x [[thread_position_in_grid]]) {"
    @" uint2 at=uint2(x%4u,(x/4u)%2u);"
    @" tickets[x]=hist.atomic_fetch_add(at,1u).x; }\n";

static int collect(id<MTLDevice> d,id<MTLCommandQueue> q,id<MTLLibrary> lib,uint32_t shiftValue) {
    NSError *error=nil;
    MTLFunctionConstantValues *values=[MTLFunctionConstantValues new];
    [values setConstantValue:&shiftValue type:MTLDataTypeUInt atIndex:7];
    id<MTLFunction> f=[lib newFunctionWithName:@"collect" constantValues:values error:&error];
    if (!f) return problem("specialize",error);
    id<MTLComputePipelineState> p=[d newComputePipelineStateWithFunction:f error:&error];
    if (!p) return problem("subgroup pipeline",error);
    id<MTLBuffer> o=[d newBufferWithLength:Threads*Fields*4 options:MTLResourceStorageModeShared];
    id<MTLBuffer> bins=[d newBufferWithLength:5*4 options:MTLResourceStorageModeShared];
    if (!o.contents || !bins.contents) return problem("result buffers",nil);
    memset(o.contents,0xff,o.length);
    memset(bins.contents,0,bins.length);
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLComputeCommandEncoder> enc=[cb computeCommandEncoder];
    if (!enc) return problem("encoder",nil);
    [enc setComputePipelineState:p];
    [enc setBuffer:o offset:0 atIndex:0];
    [enc setBuffer:bins offset:0 atIndex:1];
    [enc dispatchThreadgroups:MTLSizeMake(Groups,1,1) threadsPerThreadgroup:MTLSizeMake(Width,1,1)];
    [enc endEncoding];
    [cb commit]; [cb waitUntilCompleted];
    if (cb.status!=MTLCommandBufferStatusCompleted || cb.error) return problem("subgroup execution",cb.error);
    const uint32_t *result=o.contents;
    uint32_t sums[5]={};
    unsigned mismatches[Fields]={},bad=0;
    for (unsigned x=0;x<Threads;++x) {
        unsigned lane=x%Width,base=x-lane,first=shiftValue+3*base,v=shiftValue+3*x;
        unsigned qbase=x-(x%4),total=0,prefix=0,quad=0;
        for (unsigned j=0;j<Width;j++) {
            total+=first+3*j;
            if (j<lane) prefix+=first+3*j;
        }
        for (unsigned j=0;j<4;j++) quad+=shiftValue+3*(qbase+j);
        sums[x%5]+=v;
        unsigned want[Fields]={Width,lane,v,first+3*(Width-lane-1),first+3*(lane^4),
                               total,first+18,prefix,prefix+v,shiftValue+3*(qbase+(lane+1)%4),quad,
                               first,first+3*(Width-1)};
        for (unsigned j=0;j<Fields;j++) if (result[x*Fields+j]!=want[j]) {
            if (!mismatches[j]++) printf("field=%u x=%u got=%u want=%u\n",j,x,result[x*Fields+j],want[j]);
            bad++;
        }
    }
    printf("shiftValue=%u width=%lu fields=%u checks=%u mismatches=%u\n",shiftValue,(unsigned long)p.threadExecutionWidth,Fields,Threads*Fields,bad);
    check(p.threadExecutionWidth==Width && !bad,"subgroups, quads and specialization");
    check(!memcmp(sums,bins.contents,sizeof sums),"buffer atomic histogram");
    return 0;
}

static int histogram(id<MTLDevice> d,id<MTLCommandQueue> q) {
    NSError *error=nil;
    id<MTLLibrary> lib=[d newLibraryWithSource:atomicProgram options:nil error:&error];
    if (!lib) return problem("image atomic library",error);
    id<MTLFunction> f=[lib newFunctionWithName:@"histogram"];
    if (!f) return problem("image atomic function",nil);
    id<MTLComputePipelineState> p=[d newComputePipelineStateWithFunction:f error:&error];
    if (!p) return problem("image atomic pipeline",error);
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR32Uint
                                                                              width:4 height:2 mipmapped:NO];
    desc.usage=MTLTextureUsageShaderRead|MTLTextureUsageShaderWrite|MTLTextureUsageShaderAtomic;
    desc.storageMode=MTLStorageModeShared;
    id<MTLTexture> t=[d newTextureWithDescriptor:desc];
    id<MTLBuffer> o=[d newBufferWithLength:Threads*4 options:MTLResourceStorageModeShared];
    if (!t || !o.contents) return problem("histogram storage",nil);
    memset(o.contents,0xff,o.length);
    uint32_t bins[8]={};
    for (unsigned i=0;i<8;i++) bins[i]=i*97;
    [t replaceRegion:MTLRegionMake2D(0,0,4,2) mipmapLevel:0 withBytes:bins bytesPerRow:16];
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLComputeCommandEncoder> enc=[cb computeCommandEncoder];
    if (!enc) return problem("histogram encoder",nil);
    [enc setComputePipelineState:p];
    [enc setTexture:t atIndex:0];
    [enc setBuffer:o offset:0 atIndex:0];
    [enc dispatchThreadgroups:MTLSizeMake(Groups,1,1) threadsPerThreadgroup:MTLSizeMake(Width,1,1)];
    [enc endEncoding]; [cb commit]; [cb waitUntilCompleted];
    if (cb.status!=MTLCommandBufferStatusCompleted || cb.error) return problem("image atomic execution",cb.error);
    [t getBytes:bins bytesPerRow:16 fromRegion:MTLRegionMake2D(0,0,4,2) mipmapLevel:0];
    const uint32_t *tickets=o.contents;
    unsigned seen[8]={},bad=0;
    for (unsigned x=0;x<Threads;x++) {
        unsigned bin=x%8,n=tickets[x]-bin*97;
        if (n>=Threads/8 || (seen[bin] & (1u<<n))) bad++;
        else seen[bin]|=1u<<n;
    }
    for (unsigned i=0;i<8;i++) if (bins[i]!=i*97+Threads/8 || seen[i]!=(1u<<(Threads/8))-1) bad++;
    printf("R32Uint tickets=%d bins=8 mismatches=%u\n",Threads,bad);
    check(!bad,"image atomic tickets and final histogram");
    return 0;
}

// Each invocation owns one texel. The compare is deliberately unequal, so
// even a weak operation must return the actual value in the expected operand.
static int signedArray(id<MTLDevice> d,id<MTLCommandQueue> q) {
    NSString *src=@"#include <metal_stdlib>\nusing namespace metal;\n"
        @"kernel void levels(texture2d_array<int,access::read_write> t [[texture(0)]],"
        @" device int *out [[buffer(0)]],uint x [[thread_position_in_grid]]) {"
        @" uint2 p=uint2(x%4u,(x/4u)%4u); uint layer=x/16u;"
        @" int start=100-int(x); t.atomic_store(int4(start),p,layer);"
        @" int a=t.atomic_fetch_min(p,layer,int4(-200-int(x))).x;"
        @" int b=t.atomic_fetch_max(p,layer,int4(int(x)+77)).x;"
        @" int4 expected=int4(-999); bool success=t.atomic_compare_exchange_weak(p,layer,&expected,int4(2));"
        @" int c=t.atomic_load(p,layer).x;"
        @" out[5*x]=a; out[5*x+1]=b; out[5*x+2]=expected.x; out[5*x+3]=int(success); out[5*x+4]=c; }\n";
    NSError *error=nil;
    id<MTLLibrary> lib=[d newLibraryWithSource:src options:nil error:&error];
    if (!lib) return problem("signed atomic library",error);
    id<MTLFunction> f=[lib newFunctionWithName:@"levels"];
    if (!f) return problem("signed atomic function",nil);
    id<MTLComputePipelineState> p=[d newComputePipelineStateWithFunction:f error:&error];
    if (!p) return problem("signed atomic pipeline",error);
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR32Sint
                                                                              width:4 height:4 mipmapped:NO];
    desc.textureType=MTLTextureType2DArray;
    desc.arrayLength=2;
    desc.usage=MTLTextureUsageShaderRead|MTLTextureUsageShaderWrite|MTLTextureUsageShaderAtomic;
    desc.storageMode=MTLStorageModeShared;
    id<MTLTexture> t=[d newTextureWithDescriptor:desc];
    id<MTLBuffer> o=[d newBufferWithLength:Width*5*4 options:MTLResourceStorageModeShared];
    if (!t || !o.contents) return problem("signed atomic storage",nil);
    memset(o.contents,0xcc,o.length);
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLComputeCommandEncoder> enc=[cb computeCommandEncoder];
    if (!enc) return problem("signed atomic encoder",nil);
    [enc setComputePipelineState:p];
    [enc setTexture:t atIndex:0];
    [enc setBuffer:o offset:0 atIndex:0];
    [enc dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(Width,1,1)];
    [enc endEncoding]; [cb commit]; [cb waitUntilCompleted];
    if (cb.status!=MTLCommandBufferStatusCompleted || cb.error) return problem("signed atomic execution",cb.error);
    const int32_t *got=o.contents;
    unsigned bad=0;
    for (int x=0;x<Width;x++) {
        int want[]={100-x,-200-x,77+x,0,77+x};
        for (int j=0;j<5;j++) if (got[5*x+j]!=want[j] && ++bad<=3)
            printf("signed x=%d field=%d got=%d want=%d\n",x,j,got[5*x+j],want[j]);
    }
    printf("R32Sint layers=2 samples=%d mismatches=%u\n",Width*5,bad);
    check(!bad,"signed image min, max, compare, load and store");
    return 0;
}

static NSString *const variantProgram=
    @"#include <metal_stdlib>\nusing namespace metal;\n"
    @"constant uint2 pairFC [[function_constant(2)]];\n"
    @"constant bool flipFC [[function_constant(11)]];\n"
    @"constant bool reverseFC=is_function_constant_defined(flipFC) ? flipFC : true;\n"
    @"kernel void variant(device uint* dst [[buffer(0)]], uint i [[thread_position_in_grid]]) {"
    @" uint2 v=reverseFC ? pairFC.yx : pairFC.xy;"
    @" dst[i]=v.x*i+v.y; }\n";

static int variant(id<MTLDevice> d,id<MTLCommandQueue> q,id<MTLLibrary> lib,int choice) {
    NSError *err=nil;
    uint32_t pair[2]={(unsigned)(300+choice*41),(unsigned)(7+choice*3)};
    bool flip=choice!=0;
    MTLFunctionConstantValues *args=[MTLFunctionConstantValues new];
    [args setConstantValue:pair type:MTLDataTypeUInt2 atIndex:2];
    if (choice>=0) [args setConstantValue:&flip type:MTLDataTypeBool atIndex:11];
    id<MTLFunction> f=[lib newFunctionWithName:@"variant" constantValues:args error:&err];
    if (!f) return problem("variant specialization",err);
    id<MTLComputePipelineState> p=[d newComputePipelineStateWithFunction:f error:&err];
    if (!p) return problem("variant pipeline",err);
    id<MTLBuffer> b=[d newBufferWithLength:Width*4 options:MTLResourceStorageModeShared];
    if (!b.contents) return problem("variant buffer",nil);
    memset(b.contents,0xff,b.length);
    id<MTLCommandBuffer> cb=[q commandBuffer];
    id<MTLComputeCommandEncoder> e=[cb computeCommandEncoder];
    if (!e) return problem("variant encoder",nil);
    [e setComputePipelineState:p];
    [e setBuffer:b offset:0 atIndex:0];
    [e dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(Width,1,1)];
    [e endEncoding];
    [cb commit]; [cb waitUntilCompleted];
    if (cb.status!=MTLCommandBufferStatusCompleted || cb.error) return problem("variant execution",cb.error);
    uint32_t *result=b.contents;
    unsigned bad=0;
    for (unsigned i=0;i<Width;i++) bad+=result[i]!=pair[flip]*i+pair[!flip];
    printf("pair choice=%d checks=%d mismatches=%u first=%u expected=%u\n",choice,Width,bad,result[0],pair[!flip]);
    check(!bad,"vector and optional boolean constants");
    return 0;
}

int main(int argc,char **argv) { @autoreleasepool {
    if (argc!=2 || geteuid()==0) return 64;
    if (NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
    id<MTLDevice> d=provider(argv[1],NULL);
    if (!d || !singleProvider()) return problem("provider",nil);
    id<MTLCommandQueue> q=[d newCommandQueue];
    NSError *error=nil;
    id<MTLLibrary> lib=[d newLibraryWithSource:program options:nil error:&error];
    int rc=!lib ? problem("AIR library",error) : 0;
    if (lib) {
        rc|=collect(d,q,lib,7);
        rc|=collect(d,q,lib,901);
    }
    id<MTLLibrary> variants=[d newLibraryWithSource:variantProgram options:nil error:&error];
    if (!variants) return problem("variant library",error);
    for (int choice=-1;choice<=1;choice++) rc|=variant(d,q,variants,choice);
    rc|=histogram(d,q);
    rc|=signedArray(d,q);
    check(singleProvider(),"only the selected provider ran");
    return rc || failed;
} }
