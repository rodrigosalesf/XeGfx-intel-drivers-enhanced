// ACI-R1 · adapted from UGE R2 Lab.h. Restrict each run to one verified local
// provider. The device implementation address must belong to that exact image.
#import <IOKit/IOKitLib.h>
#import <objc/message.h>
#include <dlfcn.h>
#include <mach-o/loader.h>
#include <mach-o/dyld.h>
#include <uuid/uuid.h>
static void record(NSDictionary *);
static void *labHandle;
static NSString *labUUID;
static BOOL labLocal;
static NSString *providerUUID(const struct mach_header_64 *image){
    if(!image||image->magic!=MH_MAGIC_64)return nil;
    size_t n=image->sizeofcmds;
    const struct load_command *cmd=(const struct load_command *)(image+1);
    for(uint32_t i=0;i<image->ncmds&&n>=sizeof(*cmd);i++){
        if(cmd->cmdsize<sizeof(*cmd)||cmd->cmdsize>n)return nil;
        if(cmd->cmd==LC_UUID&&cmd->cmdsize==sizeof(struct uuid_command)){
            uuid_string_t uuid;
            uuid_unparse_upper(((const struct uuid_command*)cmd)->uuid,uuid);
            return @(uuid);
        }
        n-=cmd->cmdsize;cmd=(const struct load_command *)((const char*)cmd+cmd->cmdsize);
    }
    return nil;
}
static id<MTLDevice> labDevice(void){
    labLocal=getenv("LAB_SIBLING")&&!strcmp(getenv("LAB_SIBLING"),"1");
    const char *path=getenv("LAB_PROVIDER_EXE");
    if(!labLocal||!path||path[0]!='/'||NSClassFromString(@"XeMTLDevice"))return nil;
    labHandle=dlopen(path,RTLD_LOCAL|RTLD_NOW);
    if(!labHandle){fprintf(stderr,"%s\n",dlerror());return nil;}
    Class cls=NSClassFromString(@"XeMTLDevice");
    SEL sel=NSSelectorFromString(@"initWithAcceleratorPort:");
    Dl_info info={0};
    if(!cls||![cls instancesRespondToSelector:sel]||
       !dladdr((void*)[cls instanceMethodForSelector:sel],&info)||!info.dli_fname||
       strcmp(info.dli_fname,path))return nil;
    labUUID=providerUUID(info.dli_fbase);
    if(!labUUID||!getenv("LAB_UUID")||strcmp(labUUID.UTF8String,getenv("LAB_UUID")))return nil;
    io_service_t accel=IOServiceGetMatchingService(kIOMainPortDefault,IOServiceMatching("NMXAccel"));
    if(!accel)return nil;
    return ((id(*)(id,SEL,mach_port_t))objc_msgSend)([cls alloc],sel,accel);
}
static void labReport(void){
    unsigned providers=0;
    for(uint32_t i=0;i<_dyld_image_count();++i){
        const char *name=_dyld_get_image_name(i);
        if(name&&[[@(name) lastPathComponent] isEqual:@"NVMTLDriverXe"])++providers;
    }
    record(@{@"type":@"driver",@"uuid":labUUID,@"local":@(labLocal),@"images":@(providers)});
}
