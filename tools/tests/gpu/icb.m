// SPDX-License-Identifier: BSD-2-Clause
// GPU tests leave the CPU slots unarmed. Run CPU replay in a separate process.
#include "xe_provider.h"

enum { Slots=4, Lanes=32 };
static NSString *const source=
    @"#include <metal_stdlib>\nusing namespace metal;\n"
    @"struct Inputs {command_buffer commands [[id(0)]]; compute_pipeline_state target [[id(1)]];};\n"
    @"kernel void encode_slots(constant Inputs &a [[buffer(0)]],device uint *dst [[buffer(1)]],"
    @" device uint *span [[buffer(2)]], uint i [[thread_position_in_grid]]) {"
    @" compute_command c(a.commands,i); c.set_compute_pipeline_state(a.target);"
    @" c.set_kernel_buffer(dst+i*32u,0); c.concurrent_dispatch_threadgroups(uint3(1),uint3(32,1,1));"
    @" if(!i) { span[2]=1u; span[3]=2u; } }\n"
    @"kernel void fill_slot(device uint *dst [[buffer(0)]],uint i [[thread_position_in_grid]]) {"
    @" dst[i]+=7u+3u*i; }\n";

// First reset slots 1 and 2 on the host. Then, behind the GPU writer,
// copy source slots 1..3 to destination slots 0..2 and clear slot 1 in
// the destination. The copied commands still point at source lanes 1,3.
static int lifecycle(id<MTLDevice> d,id<MTLCommandQueue> q,
                     id<MTLComputePipelineState> pso,MTLIndirectCommandBufferDescriptor *spec,
                     id<MTLIndirectCommandBuffer> src,id<MTLBuffer> dst,
                     id<MTLComputePipelineState> writer,id<MTLBuffer> ab,id<MTLBuffer> span) {
    id<MTLIndirectCommandBuffer> copy=[d newIndirectCommandBufferWithDescriptor:spec maxCommandCount:Slots
                                                             options:MTLResourceStorageModeShared];
    if (!copy) return problem("ICB copy destination",nil);
    uint32_t *values=dst.contents;
    const char *const stages[]={"host-reset","copy-reset","source-cleared","shift-right","shift-left"};
    for (unsigned mode=0;mode<sizeof stages/sizeof stages[0];mode++) @autoreleasepool {
        if (!writer && mode<2) {
            for (unsigned i=0;i<Slots;i++) {
                id<MTLIndirectComputeCommand> cmd=[src indirectComputeCommandAtIndex:i];
                [cmd setComputePipelineState:pso];
                [cmd setKernelBuffer:dst offset:i*Lanes*4 atIndex:0];
                [cmd concurrentDispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(Lanes,1,1)];
            }
        }
        for (unsigned i=0;i<Lanes*Slots;i++) values[i]=0x4560u+i;
        id<MTLCommandBuffer> cb=[q commandBuffer];
        if (!mode) {
            [src resetWithRange:NSMakeRange(1,2)];
        } else if (mode==1) {
            if (writer) {
                id<MTLComputeCommandEncoder> e=[cb computeCommandEncoder];
                if (!e) return problem("copy writer",nil);
                [e setComputePipelineState:writer];
                [e setBuffer:ab offset:0 atIndex:0];
                [e setBuffer:dst offset:0 atIndex:1];
                [e setBuffer:span offset:0 atIndex:2];
                [e useResource:src usage:MTLResourceUsageWrite];
                [e dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(Slots,1,1)];
                [e endEncoding];
            }
            id<MTLBlitCommandEncoder> blit=[cb blitCommandEncoder];
            if (!blit) return problem("copy encoder",nil);
            [blit copyIndirectCommandBuffer:src sourceRange:NSMakeRange(1,3) destination:copy destinationIndex:0];
            [blit resetCommandsInBuffer:copy withRange:NSMakeRange(1,1)];
            [blit resetCommandsInBuffer:src withRange:NSMakeRange(0,Slots)];
            [blit endEncoding];
        } else if (mode>=3) {
            // Preserve the two active commands while shifting the region
            // in place. Neither Vulkan copy can overlap its destination.
            const unsigned from=mode==3 ? 0 : 1, to=1-from;
            id<MTLBlitCommandEncoder> blit=[cb blitCommandEncoder];
            if (!blit) return problem("in-place copy encoder",nil);
            [blit copyIndirectCommandBuffer:copy sourceRange:NSMakeRange(from,3)
                               destination:copy destinationIndex:to];
            [blit resetCommandsInBuffer:copy withRange:NSMakeRange(3*from,1)];
            [blit endEncoding];
        }
        id<MTLComputeCommandEncoder> enc=[cb computeCommandEncoder];
        if (!enc) return problem("copy replay",nil);
        [enc useResource:dst usage:MTLResourceUsageRead|MTLResourceUsageWrite];
        id<MTLIndirectCommandBuffer> replay=(mode==0 || mode==2) ? src : copy;
        [enc executeCommandsInBuffer:replay withRange:NSMakeRange(0,Slots)];
        [enc endEncoding]; [cb commit]; [cb waitUntilCompleted];
        if (cb.status!=MTLCommandBufferStatusCompleted || cb.error) return problem("copy execution",cb.error);
        unsigned bad=0;
        for (unsigned i=0;i<Lanes*Slots;i++) {
            unsigned slot=i/Lanes;
            BOOL active=mode==0 ? (slot==0 || slot==3) : mode!=2 && (slot==1 || slot==3);
            unsigned want=0x4560u+i+(active ? 7u+3u*(i%Lanes) : 0u);
            bad+=values[i]!=want;
        }
        printf("ICB %s %s values=%d mismatches=%u\n",writer ? "GPU" : "CPU",
               stages[mode],Lanes*Slots,bad);
        check(!bad,"ICB range and command order");
    }
    return 0;
}

static int exercise(id<MTLDevice> d) {
    NSError *err=nil;
    id<MTLLibrary> lib=[d newLibraryWithSource:source options:nil error:&err];
    if (!lib) return problem("icb library",err);
    id<MTLFunction> target=[lib newFunctionWithName:@"fill_slot"];
    id<MTLFunction> issue=[lib newFunctionWithName:@"encode_slots"];
    if (!target || !issue) return problem("icb functions",nil);
    MTLComputePipelineDescriptor *desc=[MTLComputePipelineDescriptor new];
    desc.computeFunction=target;
    desc.supportIndirectCommandBuffers=YES;
    id<MTLComputePipelineState> pso=[d newComputePipelineStateWithDescriptor:desc options:MTLPipelineOptionNone
                                                             reflection:NULL error:&err];
    if (!pso || !pso.supportIndirectCommandBuffers) return problem("icb target",err);
    id<MTLComputePipelineState> writer=[d newComputePipelineStateWithFunction:issue error:&err];
    if (!writer) return problem("icb writer",err);
    MTLIndirectCommandBufferDescriptor *spec=[MTLIndirectCommandBufferDescriptor new];
    spec.commandTypes=MTLIndirectCommandTypeConcurrentDispatch;
    spec.inheritBuffers=NO; spec.inheritPipelineState=NO; spec.maxKernelBufferBindCount=1;
    id<MTLIndirectCommandBuffer> icb=[d newIndirectCommandBufferWithDescriptor:spec maxCommandCount:Slots
                                                        options:MTLResourceStorageModeShared];
    id<MTLArgumentEncoder> args=[issue newArgumentEncoderWithBufferIndex:0];
    if (!icb || !args || args.encodedLength<16 || args.encodedLength>4096) return problem("icb argument layout",nil);
    id<MTLBuffer> ab=[d newBufferWithLength:args.encodedLength options:MTLResourceStorageModeShared];
    id<MTLBuffer> dst=[d newBufferWithLength:Lanes*Slots*4 options:MTLResourceStorageModeShared];
    id<MTLBuffer> span=[d newBufferWithLength:16 options:MTLResourceStorageModeShared];
    if (!ab.contents || !dst.contents || !span.contents) return problem("buffers",nil);
    memset(ab.contents,0,ab.length);
    if (!getenv("NVMTL_GPU_ICB"))
        return lifecycle(d,[d newCommandQueue],pso,spec,icb,dst,nil,nil,nil);
    [args setArgumentBuffer:ab offset:0];
    [args setIndirectCommandBuffer:icb atIndex:0];
    [args setComputePipelineState:pso atIndex:1];
    uint64_t words[2]; memcpy(words,ab.contents,sizeof words);
    if (!words[0] || !words[1] || words[0]!=icb.gpuResourceID._impl || words[1]!=pso.gpuResourceID._impl)
        return problem("compute ICB argument identity",nil);
    id<MTLCommandQueue> q=[d newCommandQueue];
    uint32_t *values=dst.contents;
    for (unsigned mode=0;mode<2;mode++) @autoreleasepool {
        for (unsigned i=0;i<Lanes*Slots;i++) values[i]=0x2300u+i;
        memset(span.contents,0,span.length);
        id<MTLCommandBuffer> cb=[q commandBuffer];
        id<MTLComputeCommandEncoder> enc=[cb computeCommandEncoder];
        if (!enc) return problem("writer encoder",nil);
        [enc setComputePipelineState:writer];
        [enc setBuffer:ab offset:0 atIndex:0];
        [enc setBuffer:dst offset:0 atIndex:1];
        [enc setBuffer:span offset:0 atIndex:2];
        [enc useResource:icb usage:MTLResourceUsageWrite];
        [enc dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(Slots,1,1)];
        [enc endEncoding];
        enc=[cb computeCommandEncoder];
        if (!enc) return problem("execution encoder",nil);
        [enc useResource:dst usage:MTLResourceUsageRead|MTLResourceUsageWrite];
        if (mode) [enc executeCommandsInBuffer:icb indirectBuffer:span indirectBufferOffset:8];
        else [enc executeCommandsInBuffer:icb withRange:NSMakeRange(0,Slots)];
        [enc endEncoding]; [cb commit]; [cb waitUntilCompleted];
        if (cb.status!=MTLCommandBufferStatusCompleted || cb.error) return problem("icb execution",cb.error);
        const uint32_t wantSpan[]={0,0,1,2};
        check(!memcmp(span.contents,wantSpan,sizeof wantSpan),"GPU wrote the indirect range");
        unsigned bad=0;
        for (unsigned i=0;i<Slots*Lanes;i++) {
            BOOL active=!mode || (i/Lanes==1 || i/Lanes==2);
            unsigned want=0x2300u+i+(active ? 7u+3u*(i%Lanes) : 0u);
            if (values[i]!=want && ++bad<=3) printf("index %u got=%u want=%u\n",i,values[i],want);
        }
        printf("gpu-icb mode=%u slots=%d values=%d mismatches=%u\n",mode,Slots,Lanes*Slots,bad);
        check(!bad,"GPU-authored dispatch and resource offsets");
    }
    return lifecycle(d,q,pso,spec,icb,dst,writer,ab,span);
}

enum { Tile=16, Width=Slots*Tile, Height=32 };
static NSString *const renderSource=
    @"#include <metal_stdlib>\nusing namespace metal;\n"
    @"struct Draw { command_buffer commands [[id(0)]]; render_pipeline_state target [[id(1)]]; };\n"
    @"kernel void make_draws(constant Draw& a [[buffer(0)]], device float2* pos [[buffer(1)]],"
    @"device float4* palette [[buffer(2)]], device uint* span [[buffer(3)]],"
    @"device ushort *idx16 [[buffer(4)]], device uint *idx32 [[buffer(5)]], uint i [[thread_position_in_grid]]) {"
    @" render_command c(a.commands,i); c.set_render_pipeline_state(a.target);"
    @" c.set_vertex_buffer(pos+i*6u,0); c.set_fragment_buffer(palette+i,0);"
    @" if(i==0) c.draw_primitives(primitive_type::triangle,0,6,1);"
    @" else if(i==2) c.draw_indexed_primitives(primitive_type::triangle,6,idx32+i*8u,1);"
    @" else c.draw_indexed_primitives(primitive_type::triangle,6,idx16+i*8u,1);"
    @" if(!i) { span[2]=1; span[3]=2; } }\n"
    @"vertex float4 positions(device const float2* points [[buffer(0)]], uint i [[vertex_id]]) {"
    @" return float4(points[i],0,1); }\n"
    @"fragment float4 paint(constant float4& rgba [[buffer(0)]]) { return rgba; }\n";

static int draw(id<MTLDevice> d) {
    NSError *err=nil;
    id<MTLLibrary> lib=[d newLibraryWithSource:renderSource options:nil error:&err];
    if (!lib) return problem("icb render library",err);
    id<MTLFunction> issue=[lib newFunctionWithName:@"make_draws"];
    MTLRenderPipelineDescriptor *desc=[MTLRenderPipelineDescriptor new];
    desc.vertexFunction=[lib newFunctionWithName:@"positions"];
    desc.fragmentFunction=[lib newFunctionWithName:@"paint"];
    desc.colorAttachments[0].pixelFormat=MTLPixelFormatBGRA8Unorm;
    desc.supportIndirectCommandBuffers=YES;
    if (!issue || !desc.vertexFunction || !desc.fragmentFunction) return problem("render functions",nil);
    id<MTLRenderPipelineState> pso=[d newRenderPipelineStateWithDescriptor:desc error:&err];
    if (!pso || !pso.supportIndirectCommandBuffers) return problem("render target",err);
    id<MTLComputePipelineState> writer=[d newComputePipelineStateWithFunction:issue error:&err];
    if (!writer) return problem("render writer",err);
    MTLIndirectCommandBufferDescriptor *spec=[MTLIndirectCommandBufferDescriptor new];
    spec.commandTypes=MTLIndirectCommandTypeDraw|MTLIndirectCommandTypeDrawIndexed;
    spec.inheritBuffers=NO; spec.inheritPipelineState=NO;
    spec.maxVertexBufferBindCount=1; spec.maxFragmentBufferBindCount=1;
    id<MTLIndirectCommandBuffer> icb=[d newIndirectCommandBufferWithDescriptor:spec maxCommandCount:Slots
                                                        options:MTLResourceStorageModeShared];
    id<MTLArgumentEncoder> args=[issue newArgumentEncoderWithBufferIndex:0];
    if (!icb || !args || args.encodedLength<16 || args.encodedLength>4096) return problem("draw argument layout",nil);
    id<MTLBuffer> ab=[d newBufferWithLength:args.encodedLength options:MTLResourceStorageModeShared];
    id<MTLBuffer> pos=[d newBufferWithLength:Slots*6*2*sizeof(float) options:MTLResourceStorageModeShared];
    id<MTLBuffer> colors=[d newBufferWithLength:Slots*4*sizeof(float) options:MTLResourceStorageModeShared];
    id<MTLBuffer> span=[d newBufferWithLength:16 options:MTLResourceStorageModeShared];
    id<MTLBuffer> idx16=[d newBufferWithLength:Slots*8*sizeof(uint16_t) options:MTLResourceStorageModeShared];
    id<MTLBuffer> idx32=[d newBufferWithLength:Slots*8*4 options:MTLResourceStorageModeShared];
    if (!idx16.contents || !idx32.contents || !ab.contents || !pos.contents || !colors.contents || !span.contents) return problem("draw buffers",nil);
    memset(ab.contents,0,ab.length);
    [args setArgumentBuffer:ab offset:0];
    [args setIndirectCommandBuffer:icb atIndex:0];
    [args setRenderPipelineState:pso atIndex:1];
    uint64_t words[2]; memcpy(words,ab.contents,sizeof words);
    if (!words[0] || !words[1] || words[0]!=icb.gpuResourceID._impl || words[1]!=pso.gpuResourceID._impl)
        return problem("render ICB argument identity",nil);
    const float rgba[Slots][4]={{1,0,0,1},{0,1,0,1},{0,0,1,1},{1,1,0,1}};
    const uint32_t pixels[Slots]={0xffff0000u,0xff00ff00u,0xff0000ffu,0xffffff00u};
    memcpy(colors.contents,rgba,sizeof rgba);
    // Slot zero is a direct draw. The others need the correct index
    // stream, vertex base and fragment palette to cover their tile.
    memset(idx16.contents,0,idx16.length);
    memset(idx32.contents,0,idx32.length);
    for (unsigned k=0;k<Slots;k++) {
        float l=-1.f+0.5f*k, r=l+0.5f;
        const float vertices[]={l,-1, r,-1, r,1, l,-1, r,1, l,1};
        const float indexed[]={l,-1, r,-1, r,1, l,1, l,-1, l,-1};
        memcpy((float*)pos.contents+k*12,k ? indexed : vertices,sizeof vertices);
        const uint16_t left[8]={0,1,2,0,2,3,0,0};
        const uint32_t right[8]={0,1,3,1,2,3,0,0};
        if (k==1 || k==3) memcpy((uint16_t*)idx16.contents+k*8,left,sizeof left);
        if (k==2) memcpy((uint32_t*)idx32.contents+k*8,right,sizeof right);
    }
    id<MTLCommandQueue> q=[d newCommandQueue];
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                      width:Width height:Height mipmapped:NO];
    td.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
    td.storageMode=MTLStorageModeShared;
    id<MTLTexture> color=[d newTextureWithDescriptor:td];
    if (!color) return problem("color texture",nil);
    for (unsigned mode=0;mode<2;mode++) @autoreleasepool {
        memset(span.contents,0,span.length);
        id<MTLCommandBuffer> cb=[q commandBuffer];
        id<MTLComputeCommandEncoder> e=[cb computeCommandEncoder];
        if (!e) return problem("render writer encoder",nil);
        [e setComputePipelineState:writer];
        [e setBuffer:ab offset:0 atIndex:0];
        [e setBuffer:pos offset:0 atIndex:1];
        [e setBuffer:colors offset:0 atIndex:2];
        [e setBuffer:span offset:0 atIndex:3];
        [e setBuffer:idx16 offset:0 atIndex:4];
        [e setBuffer:idx32 offset:0 atIndex:5];
        [e useResource:icb usage:MTLResourceUsageWrite];
        [e dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(Slots,1,1)];
        [e endEncoding];
        MTLRenderPassDescriptor *pass=[MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture=color;
        pass.colorAttachments[0].loadAction=MTLLoadActionClear;
        pass.colorAttachments[0].storeAction=MTLStoreActionStore;
        pass.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,1);
        id<MTLRenderCommandEncoder> r=[cb renderCommandEncoderWithDescriptor:pass];
        if (!r) return problem("render encoder",nil);
        [r useResource:idx16 usage:MTLResourceUsageRead stages:MTLRenderStageVertex];
        [r useResource:idx32 usage:MTLResourceUsageRead stages:MTLRenderStageVertex];
        [r useResource:pos usage:MTLResourceUsageRead stages:MTLRenderStageVertex];
        [r useResource:colors usage:MTLResourceUsageRead stages:MTLRenderStageFragment];
        if (mode) [r executeCommandsInBuffer:icb indirectBuffer:span indirectBufferOffset:8];
        else [r executeCommandsInBuffer:icb withRange:NSMakeRange(0,Slots)];
        [r endEncoding]; [cb commit]; [cb waitUntilCompleted];
        if (cb.status!=MTLCommandBufferStatusCompleted || cb.error) return problem("draw execution",cb.error);
        const uint32_t wantSpan[]={0,0,1,2};
        check(!memcmp(span.contents,wantSpan,sizeof wantSpan),"GPU wrote the draw range");
        uint32_t values[Width*Height]; memset(values,0x33,sizeof values);
        [color getBytes:values bytesPerRow:Width*4 fromRegion:MTLRegionMake2D(0,0,Width,Height) mipmapLevel:0];
        unsigned bad=0;
        for (unsigned i=0;i<Width*Height;i++) {
            const unsigned tile=i%Width/Tile;
            BOOL active=!mode || (tile==1 || tile==2);
            uint32_t want=active ? pixels[tile] : 0xff000000u;
            if (values[i]!=want && ++bad<=3) printf("pixel %u got=%08x want=%08x\n",i,values[i],want);
        }
        printf("gpu-draw mode=%u slots=%d pixels=%d mismatches=%u\n",mode,Slots,Width*Height,bad);
        check(!bad,"GPU-authored draw, vertex and fragment offsets");
    }
    return 0;
}

int main(int argc,char **argv) { @autoreleasepool {
    if (argc!=2 || geteuid()==0) return 64;
    if (NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
    id<MTLDevice> d=provider(argv[1],NULL);
    if (!d || !singleProvider()) return problem("provider",nil);
    int result=exercise(d);
    if (getenv("NVMTL_GPU_ICB")) result|=draw(d);
    check(singleProvider(),"only the selected XeGfx provider ran");
    return result || failed;
} }
