// XeGfx VFE. Verify storage visibility across legal pipeline changes,
// identity views and rebinding. Local clients never publish a surface.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include <time.h>
#include "Lab.h"

static void record(NSDictionary *row) {
    NSData *data=[NSJSONSerialization dataWithJSONObject:row options:NSJSONWritingSortedKeys error:NULL];
    if(!data || fwrite(data.bytes,1,data.length,stdout)!=data.length)exit(74);
    putchar('\n');fflush(stdout);
}
#define CHECK(x) do { if(!(x)){fprintf(stderr,"check %d: %s\n",__LINE__,#x);return 2;} } while(0)
static NSString *const src=
 @"#include <metal_stdlib>\nusing namespace metal;\n"
 "kernel void ink(texture2d<float,access::write> t [[texture(0)]],constant uint &s [[buffer(0)]],"
 "uint2 p [[thread_position_in_grid]]) { uint4 v=uint4((p.x+s)%256,(p.y+s)%256,(p.x+p.y+s)%256,255);"
 " if(p.x<t.get_width()-2 && p.y<t.get_height()-2)t.write(float4(v)/255.f,p+uint2(1)); }\n"
 "kernel void ink1(texture2d<float,access::write> t [[texture(1)]],constant uint &s [[buffer(0)]],"
 "uint2 p [[thread_position_in_grid]]) { uint4 v=uint4((p.x+s)%256,(p.y+s)%256,(p.x+p.y+s)%256,255);"
 " t.write(float4(v)/255.f,p+uint2(1)); }\n"
 "kernel void inspect(texture2d<float,access::read> t [[texture(0)]],device uint4 *out [[buffer(1)]],"
 "uint2 p [[thread_position_in_grid]]) { if(p.x==0 && p.y==0)out[0]=uint4(round(t.read(uint2(1))*255.f)); }\n"
 "kernel void duo(texture2d<float,access::write> t [[texture(0)]],texture2d<float,access::write> u [[texture(1)]],"
 "constant uint &s [[buffer(0)]],uint2 p [[thread_position_in_grid]]) {"
 " uint4 a=uint4((p.x+s)%256,(p.y+s)%256,(p.x+p.y+s)%256,255);"
 " uint4 b=uint4((p.x+s+1)%256,(p.y+s+1)%256,(p.x+p.y+s+1)%256,255);"
 " t.write(float4(a)/255.f,p+uint2(1));u.write(float4(b)/255.f,p+uint2(1)); }\n";
static uint64_t clockNS(void){return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}
static IOSurfaceRef surface(unsigned w,unsigned h,unsigned pitch,BOOL bgra){
    NSDictionary *desc=@{(id)kIOSurfaceWidth:@(w),(id)kIOSurfaceHeight:@(h),
        (id)kIOSurfaceBytesPerRow:@(pitch),(id)kIOSurfaceBytesPerElement:@4,
        (id)kIOSurfacePixelFormat:@((uint32_t)(bgra?'BGRA':'RGBA'))};
    IOSurfaceRef s=IOSurfaceCreate((__bridge CFDictionaryRef)desc);
    if(!s||IOSurfaceGetAllocSize(s)<pitch*h||IOSurfaceGetBytesPerRow(s)!=pitch||IOSurfaceLock(s,0,NULL))return NULL;
    memset(IOSurfaceGetBaseAddress(s),0xa5,pitch*h);
    if(IOSurfaceUnlock(s,0,NULL))return NULL;
    return s;
}
static unsigned errors(IOSurfaceRef s,unsigned w,unsigned h,unsigned pitch,BOOL bgra,unsigned above,unsigned below,
                       unsigned *guard,unsigned *old,unsigned initial,unsigned *olderWrite) {
    unsigned wrong=0;
    if(IOSurfaceLock(s,kIOSurfaceLockReadOnly,NULL))exit(74);
    const uint8_t *b=IOSurfaceGetBaseAddress(s);
    for(unsigned y=0;y<h;y++){
        const uint8_t *r=b+y*pitch;
        for(unsigned x=0;x<w;x++){
            const uint8_t *v=r+x*4;
            if(!x||!y||x==w-1||y==h-1){for(unsigned k=0;k<4;k++)*guard+=v[k]!=165;continue;}
            unsigned seed=(y<=((h-2)/2))?above:below;
            unsigned r0=(x-1+seed)%256,g0=(y-1+seed)%256,b0=(x+y-2+seed)%256;
            const BOOL mismatch=v[bgra?2:0]!=r0||v[1]!=g0||v[bgra?0:2]!=b0||v[3]!=255;
            wrong+=mismatch;
            if(mismatch && initial<256 && seed!=initial && v[3]==255)
                *olderWrite += v[bgra?2:0]==(x-1+initial)%256 && v[1]==(y-1+initial)%256 &&
                               v[bgra?0:2]==(x+y-2+initial)%256;
            *old+=v[0]==165&&v[1]==165&&v[2]==165&&v[3]==165;
        }
        for(unsigned x=4*w;x<pitch;x++)*guard+=r[x]!=165;
    }
    if(IOSurfaceUnlock(s,kIOSurfaceLockReadOnly,NULL))exit(74);
    return wrong;
}
static id<MTLComputePipelineState> make(id<MTLDevice> d,id<MTLLibrary> lib,NSString *name){
    NSError *err=nil;
    id<MTLComputePipelineState> p=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:name] error:&err];
    if(!p)fprintf(stderr,"%s\n",err.description.UTF8String);
    return p;
}
static void launch(id<MTLDevice> d,id<MTLComputeCommandEncoder> e,unsigned w,unsigned h,unsigned seed,unsigned groups) {
    [e setBytes:&seed length:sizeof seed atIndex:0];
    if(groups==2){
        const uint32_t shape[]={(w-2)/8,(h-2)/8,1};
        id<MTLBuffer> args=[d newBufferWithBytes:shape length:sizeof shape options:MTLResourceStorageModeShared];
        if(!args)exit(2);
        [e dispatchThreadgroupsWithIndirectBuffer:args indirectBufferOffset:0 threadsPerThreadgroup:MTLSizeMake(8,8,1)];
    }else if(groups)[e dispatchThreadgroups:MTLSizeMake((w-2)/8,(h-2)/8,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
    else [e dispatchThreads:MTLSizeMake(w-2,h-2,1) threadsPerThreadgroup:MTLSizeMake(8,8,1)];
}
enum { BASIC, VIEW, SWITCH, REBIND, REPLACE, MULTI, EXPLICIT, PERSIST, BINDRANGE, RETURN,
       PARTIAL, MOVE, NEXTSLOT, DROP, DROPARRAY, VIEWCHANGE, NEXTENC, CASES };
static int test(id<MTLDevice> d,id<MTLCommandQueue> q,id<MTLComputePipelineState> paint,
                id<MTLComputePipelineState> inspect,id<MTLComputePipelineState> duo,
                id<MTLComputePipelineState> paint1,unsigned scenario,BOOL bgra,unsigned groups,unsigned batch,
                unsigned repetitions,unsigned w,unsigned h,unsigned startRound) {
    const char *names[]={"root","view","read-then-write","repeat-binding","replace-alias","paired",
                         "explicit-switch","write-read-write","array-switch","return-to-root",
                         "partial-return","move-slot","next-slot","unbind","unbind-range","view-switch","new-encoder"};
    _Static_assert(sizeof names/sizeof *names==CASES,"scenario names");
    const unsigned pitch=((w*4+255)&~255u)+256;
    BOOL pair=scenario==MULTI||scenario==MOVE;
    unsigned count=pair?2:(scenario==REBIND?batch:1);
    IOSurfaceRef pages[16]={0};
    id<MTLTexture> tex[16]={nil};
    MTLTextureDescriptor *desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:
        bgra?MTLPixelFormatBGRA8Unorm:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO];
    desc.storageMode=MTLStorageModeShared;
    desc.usage=scenario==EXPLICIT?(MTLTextureUsageShaderWrite|MTLTextureUsageShaderRead):MTLTextureUsageUnknown;
    uint64_t createNS=0;
    for(unsigned i=0;i<count;i++){
        pages[i]=surface(w,h,pitch,bgra);CHECK(pages[i]);
        const uint64_t start=clockNS();
        tex[i]=[d newTextureWithDescriptor:desc iosurface:pages[i] plane:0];
        createNS+=clockNS()-start;
        CHECK(tex[i]);
    }
    if(scenario==VIEW||scenario==VIEWCHANGE){tex[0]=[tex[0] newTextureViewWithPixelFormat:desc.pixelFormat];CHECK(tex[0]);}
    id<MTLTexture> alternate=nil;
    if(scenario==REPLACE||scenario==RETURN||scenario==PARTIAL||scenario==NEXTSLOT||
       scenario==DROP||scenario==DROPARRAY||scenario==NEXTENC){
        desc.usage=MTLTextureUsageShaderRead|MTLTextureUsageShaderWrite;
        alternate=[d newTextureWithDescriptor:desc iosurface:pages[0] plane:0];CHECK(alternate);
    }
    id<MTLBuffer> probe=[d newBufferWithLength:16 options:MTLResourceStorageModeShared];CHECK(probe.contents);
    unsigned total=0;
    for(unsigned rep=0;rep<repetitions;rep++)@autoreleasepool{
        const unsigned seed=((startRound+rep)*41+19)%128;
        unsigned tags[16]={0};
        memset(probe.contents,0,16);
        BOOL readFirst=scenario==SWITCH||scenario==EXPLICIT||scenario==BINDRANGE||scenario==VIEWCHANGE;
        uint64_t t=clockNS(),cpu=clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID);
        id<MTLCommandBuffer> cb=[q commandBuffer];CHECK(cb);
        id<MTLComputeCommandEncoder> enc=[cb computeCommandEncoder];CHECK(enc);
        if(readFirst){
            [enc setComputePipelineState:inspect];
            if(scenario==BINDRANGE){
                const id<MTLTexture> __unsafe_unretained views[]={tex[0]};
                [enc setTextures:views withRange:NSMakeRange(0,1)];
            }else [enc setTexture:tex[0] atIndex:0];
            [enc setBuffer:probe offset:0 atIndex:1];
            [enc dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
            [enc memoryBarrierWithScope:MTLBarrierScopeTextures];
        }
        [enc setComputePipelineState:pair?duo:paint];
        if(pair){
            [enc setTexture:tex[0] atIndex:0];
            // Move the first owner to a second writable slot before replacing slot zero.
            [enc setTexture:tex[scenario==MOVE?0:1] atIndex:1];
            if(scenario==MOVE)[enc setTexture:tex[1] atIndex:0];
            tags[0]=seed+(scenario==MOVE);tags[1]=seed+(scenario!=MOVE);launch(d,enc,w,h,seed,groups);
        }else{
            for(unsigned i=0;i<count;i++){
                if(!readFirst)[enc setTexture:tex[i] atIndex:0];
                tags[i]=seed+i;launch(d,enc,w,h,tags[i],groups);
            }
        }
        if(alternate){
            [enc memoryBarrierWithScope:MTLBarrierScopeTextures];
            if(scenario==NEXTENC){
                [enc endEncoding];enc=[cb computeCommandEncoder];CHECK(enc);[enc setComputePipelineState:paint];
            }
            if(scenario==NEXTSLOT||scenario==DROP||scenario==DROPARRAY){
                if(scenario==DROP)[enc setTexture:nil atIndex:0];
                if(scenario==DROPARRAY){
                    const id<MTLTexture> __unsafe_unretained views[]={nil,alternate};
                    [enc setTextures:views withRange:NSMakeRange(0,2)];
                }else [enc setTexture:alternate atIndex:1];
                [enc setComputePipelineState:paint1];
            }else [enc setTexture:alternate atIndex:0];
            tags[0]=seed+7;launch(d,enc,w,h,tags[0],groups);
            if(scenario==RETURN||scenario==PARTIAL){
                [enc memoryBarrierWithScope:MTLBarrierScopeTextures];
                [enc setTexture:tex[0] atIndex:0];tags[0]=seed+13;
                launch(d,enc,w,scenario==PARTIAL?(h-2)/2+2:h,tags[0],groups);
            }
        }
        if(scenario==PERSIST){
            [enc memoryBarrierWithScope:MTLBarrierScopeTextures];
            [enc setComputePipelineState:inspect];[enc setBuffer:probe offset:0 atIndex:1];
            [enc dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
            [enc memoryBarrierWithScope:MTLBarrierScopeTextures];
            [enc setComputePipelineState:paint];tags[0]=seed+17;launch(d,enc,w,h,tags[0],groups);
        }
        [enc endEncoding];uint64_t submit=clockNS();
        [cb commit];uint64_t committed=clockNS();[cb waitUntilCompleted];
        uint64_t end=clockNS(),cpuEnd=clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID);
        CHECK(cb.status==MTLCommandBufferStatusCompleted&&!cb.error);
        unsigned bad=0,guard=0,old=0,readBad=0,olderWrite=0;
        for(unsigned i=0;i<count;i++)bad+=errors(pages[i],w,h,pitch,bgra,tags[i],
                                                      scenario==PARTIAL?seed+7:tags[i],&guard,&old,alternate?seed:256,&olderWrite);
        uint64_t readEnd=clockNS();
        if(readFirst||scenario==PERSIST){
            uint32_t *p=probe.contents;
            unsigned value=scenario==PERSIST?seed:(rep?((rep-1)*41+19)%128:165);
            readBad=p[0]!=value||p[1]!=value||p[2]!=value||p[3]!=((readFirst&&!rep)?165:255);
        }
        total+=!!(bad||guard||readBad);
        record(@{@"type":@"frame",@"case":@(names[scenario]),@"format":bgra?@"BGRA":@"RGBA",
                 @"groups":@(groups),@"targets":@(count),@"round":@(startRound+rep),
                 @"width":@(w),@"height":@(h),@"verify_ns":@(readEnd-end),@"pixels":@((w-2)*(h-2)*count),
                 @"bad":@(bad),@"guard":@(guard),@"old":@(old),@"probe_bad":@(readBad),@"older_write":@(olderWrite),
                 @"create_ns":@(createNS),@"encode_ns":@(submit-t),@"commit_ns":@(committed-submit),
                 @"cpu_ns":@(cpuEnd-cpu),@"total_ns":@(end-t)});
    }
    for(unsigned i=0;i<count;i++)CFRelease(pages[i]);
    return total?1:0;
}
int main(int argc,char **argv){@autoreleasepool{
    CHECK(getenv("LAB_SIBLING")&&!strcmp(getenv("LAB_SIBLING"),"1"));
    id<MTLDevice> d=labDevice();CHECK(d&&labLocal&&labHandle&&labUUID);
    id<MTLCommandQueue> q=[d newCommandQueue];CHECK(q);
    NSError *err=nil;
    id<MTLLibrary> lib=[d newLibraryWithSource:src options:nil error:&err];
    if(!lib)fprintf(stderr,"%s\n",err.description.UTF8String);
    CHECK(lib);
    id<MTLComputePipelineState> paint=make(d,lib,@"ink"),inspect=make(d,lib,@"inspect"),duo=make(d,lib,@"duo");
    id<MTLComputePipelineState> paint1=make(d,lib,@"ink1");
    CHECK(paint&&inspect&&duo&&paint1);
    unsigned failed=0;
    if(argc==1||(argc==2&&!strcmp(argv[1],"matrix"))){
        for(int fmt=0;fmt<2;fmt++)for(int groups=0;groups<(argc==1?2:3);groups++)
        for(int c=0;c<(argc==1?PARTIAL:CASES);c++)@autoreleasepool{
            int rc=test(d,q,paint,inspect,duo,paint1,c,fmt,groups,5,2,98,50,0);
            if(rc>1)return rc;
            failed+=rc;
        }
    }else{
        CHECK(argc==4);
        BOOL fresh=!strcmp(argv[1],"fresh");
        unsigned count=fresh?1:atoi(argv[1]),rounds=atoi(argv[2]);
        CHECK(count>=1&&count<=16&&rounds>=1&&rounds<=300&&(!strcmp(argv[3],"BGRA")||!strcmp(argv[3],"RGBA")));
        for(unsigned i=0;i<(fresh?rounds:1);i++)@autoreleasepool{
            int rc=test(d,q,paint,inspect,duo,paint1,fresh?BASIC:REBIND,!strcmp(argv[3],"BGRA"),0,count,
                        fresh?1:rounds,fresh?1280:642,fresh?720:362,i);
            if(rc>1)return rc;
            failed+=rc;
        }
    }
    labReport();return failed?1:0;
}}
