// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Included by NVMTLLibraryLoad.m. One native cache per archive, with no
// disk I/O on ordinary pipeline creation. Never serialize an app's other PSOs.
// https://developer.apple.com/documentation/metal/mtlbinaryarchive
// https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPipelineCacheData.html
enum {
    // Bump the binding ABI on incompatible changes to the Metal-to-Vulkan
    // pipeline layout that are not reflected by the translator mode tag.
    XeArchiveVersion = 3, XeArchiveBindingABI = 1,
    XeArchiveEntries = 4096, XeArchiveModule = 16 << 20,
    XeArchiveShaders = 64 << 20, XeArchiveFile = 132 << 20
};

@interface NVMTLBinaryArchive : NSObject <MTLBinaryArchive> {
@public
    NSMutableDictionary<NSString *, NSArray<NSData *> *> *_entries;
    NSUInteger _bytes;
    void *_cache;
    uint32_t _driver;
    NSString *_label;
}
- (BOOL)store:(NSArray<NSData *> *)modules key:(NSString *)key error:(NSError **)err;
@end

static BOOL xe_archive_error(NSError **err, NSInteger code, NSString *message)
{
    if (err) *err = [NSError errorWithDomain:MTLBinaryArchiveDomain code:code
                                   userInfo:@{NSLocalizedDescriptionKey:message}];
    return NO;
}

static NSString *xe_archive_hash(NSData *data)
{
    if (!data || data.length > UINT32_MAX) return nil;
    unsigned char h[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(data.bytes,(CC_LONG)data.length,h);
    char hex[sizeof h*2+1];
    for (size_t i=0;i<sizeof h;++i) snprintf(hex+2*i,3,"%02x",h[i]);
    return @(hex);
}

// Check instruction boundaries and the entry point before accepting a record.
// The consumer also compares every byte to the resolved application stages.
// Archived data is never a way to substitute a different application's module.
static BOOL xe_archive_spirv(NSData *module)
{
    if (![module isKindOfClass:NSData.class] || module.length < 40 ||
        module.length > XeArchiveModule || module.length % 4) return NO;
    const uint8_t *p = module.bytes;
    uint32_t h[5]; memcpy(h,p,sizeof h);
    if (h[0]!=0x07230203 || !h[3] || h[4]) return NO;
    BOOL entry = NO;
    for (NSUInteger i=sizeof h; i<module.length;) {
        uint32_t op; memcpy(&op,p+i,4);
        size_t size=(op>>16)*4;
        if (!size || size>module.length-i) return NO;
        if ((op&0xffff)==15 && size>=16) entry=YES;
        i+=size;
    }
    return entry;
}

static id xe_archive_function(id<MTLFunction> f)
{
    if (!f) return NSNull.null;
    if (![(id)f isKindOfClass:NVMTLFunction.class]) return nil;
    NVMTLFunction *fn=(NVMTLFunction *)f;
    return @[fn->_fname ?: @"", fn->_stage ?: @"", fn->_fc ?: @{}];
}

// Normalize only pipeline state. Labels and binaryArchives do not change a
// pipeline. Use the final linked stages, after stage-in and varying rewrites.
static NSString *xe_archive_key(id desc, NSArray<NSData *> *modules)
{
    NSMutableArray *state = [NSMutableArray new];
    if ([desc isKindOfClass:MTLComputePipelineDescriptor.class]) {
        MTLComputePipelineDescriptor *d=desc;
        id k=xe_archive_function(d.computeFunction); if (!k) return nil;
        MTLSize t=nvmtl_desc_size(d,@selector(requiredThreadsPerThreadgroup));
        [state addObject:@[@"compute",k,@(d.maxTotalThreadsPerThreadgroup),
            @(d.threadGroupSizeIsMultipleOfThreadExecutionWidth),@(d.supportIndirectCommandBuffers),
            @(t.width),@(t.height),@(t.depth)]];
        MTLStageInputOutputDescriptor *si=d.stageInputDescriptor;
        if (si) [state addObject:@[@(si.indexType),@(si.indexBufferIndex)]];
        for (NSUInteger i=0;i<31;++i) {
            [state addObject:@(d.buffers[i].mutability)];
            if (!si || si.attributes[i].format==MTLAttributeFormatInvalid) continue;
            MTLAttributeDescriptor *a=si.attributes[i];
            if (a.bufferIndex>=31) return nil;
            MTLBufferLayoutDescriptor *l=si.layouts[a.bufferIndex];
            [state addObject:@[@(i),@(a.format),@(a.bufferIndex),@(a.offset),@(l.stride),@(l.stepFunction),@(l.stepRate)]];
        }
    } else if ([desc isKindOfClass:MTLRenderPipelineDescriptor.class]) {
        MTLRenderPipelineDescriptor *d=desc;
        id v=xe_archive_function(d.vertexFunction),f=xe_archive_function(d.fragmentFunction);
        if (!v || !f) return nil;
        [state addObject:@[@"render",v,f,@(d.rasterSampleCount),@(d.alphaToCoverageEnabled),
            @(d.alphaToOneEnabled),@(d.rasterizationEnabled),@(d.depthAttachmentPixelFormat),
            @(d.stencilAttachmentPixelFormat),@(d.inputPrimitiveTopology),@(d.maxVertexAmplificationCount),
            @(d.supportIndirectCommandBuffers),@(d.tessellationPartitionMode),@(d.maxTessellationFactor),
            @(d.tessellationFactorScaleEnabled),@(d.tessellationFactorFormat),@(d.tessellationControlPointIndexType),
            @(d.tessellationFactorStepFunction),@(d.tessellationOutputWindingOrder)]];
        for (NSUInteger i=0;i<8;++i) {
            MTLRenderPipelineColorAttachmentDescriptor *c=d.colorAttachments[i];
            [state addObject:@[@(c.pixelFormat),@(c.writeMask),@(c.blendingEnabled),
                @(c.sourceRGBBlendFactor),@(c.destinationRGBBlendFactor),@(c.rgbBlendOperation),
                @(c.sourceAlphaBlendFactor),@(c.destinationAlphaBlendFactor),@(c.alphaBlendOperation)]];
        }
        MTLVertexDescriptor *vd=d.vertexDescriptor;
        for (NSUInteger i=0;i<31;++i) {
            [state addObject:@[@(d.vertexBuffers[i].mutability),@(d.fragmentBuffers[i].mutability)]];
            if (!vd || vd.attributes[i].format==MTLVertexFormatInvalid) continue;
            MTLVertexAttributeDescriptor *a=vd.attributes[i];
            if (a.bufferIndex>=31) return nil;
            MTLVertexBufferLayoutDescriptor *l=vd.layouts[a.bufferIndex];
            [state addObject:@[@(i),@(a.format),@(a.bufferIndex),@(a.offset),@(l.stride),@(l.stepFunction),@(l.stepRate)]];
        }
    } else {
        id fn=xe_archive_function(desc); if (!fn || !desc) return nil;
        [state addObject:@[@"function",fn]];
    }
    for (NSData *module in modules) {
        if (!xe_archive_spirv(module)) return nil;
        [state addObject:xe_archive_hash(module)];
    }
    if (![NSJSONSerialization isValidJSONObject:state]) return nil;
    return xe_archive_hash([NSJSONSerialization dataWithJSONObject:state options:NSJSONWritingSortedKeys error:NULL]);
}

static int nvmtl_table_ubo(void);
static int nvmtl_align_guard_on(void);

// Keep the same lowering pass fingerprint as the lowered-module cache.
// Capture plugin-wide modes once after nvmtl_xlate_ready finalized the layout.
static NSString *xe_archive_lowering(void)
{
    static dispatch_once_t once;
    static NSString *identity;
    dispatch_once(&once, ^{
#ifdef NVMTL_LOWER_PASSES
        const char *passes = NVMTL_LOWER_PASSES;
#else
        char passes[NVMTL_SPVCACHE_TAG_MAX];
        if (!nvmtl_translator_uuid_tag((const void *)xe_archive_lowering,passes,sizeof passes)) return;
#endif
        identity = [NSString stringWithFormat:@"%s-%d%d%d%d%d%d%d", passes, !!nvmtl_table_ubo(),
            !!nvmtl_align_guard_on(), !!nvmtl_fc_spec_on(), !!xg_simd32_wanted(),
            !!getenv("NVMTL_NO_TG_LINEARIZE"), !!getenv("NVMTL_NO_AIR_ALIGN"), !!getenv("NVMTL_NO_WIDE_WORD_LOAD")];
    });
    return identity;
}

// Integrity over deterministic values, independent of property-list key order.
// This detects truncation and accidental corruption. It is not a signature.
static NSString *xe_archive_checksum(NSDictionary *entries, NSData *cache, uint32_t driver)
{
    NSMutableArray *items = [NSMutableArray arrayWithObjects:@(XeArchiveVersion),@(XeArchiveBindingABI),
        @(gXlateTag),xe_archive_lowering(),@(driver),xe_archive_hash(cache),nil];
    for (NSString *key in [entries.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        NSArray *modules=entries[key];
        [items addObject:key]; [items addObject:@(modules.count)];
        for (NSData *module in modules) [items addObject:xe_archive_hash(module)];
    }
    return xe_archive_hash([NSJSONSerialization dataWithJSONObject:items options:0 error:NULL]);
}

XeArchiveUse *xe_archive_use(id desc, MTLPipelineOption options, NVMTLBinaryArchive *writer)
{
    BOOL strict=(options & MTLPipelineOptionFailOnBinaryArchiveMiss)!=0;
    if (!writer && !strict && !NVMTL_SINCE(11.0,NSArray *,[desc binaryArchives],nil).count) return nil;
    XeArchiveUse *use=[XeArchiveUse new];
    use->_owner=writer; use->_record=writer!=nil; use->_strict=strict;
    return use;
}

@implementation XeArchiveUse
- (BOOL)select:(NSArray<NSData *> *)modules descriptor:(id)desc error:(NSError **)err
{
    _modules=modules;
    _key=xe_archive_key(desc,modules);
    if (_record) {
        if (!_key) return xe_archive_error(err,MTLBinaryArchiveErrorCompilationFailure,@"Cannot identify the resolved shader stages");
        _native=_owner->_cache;
        return YES;
    }
    if (_key) for (id object in [desc binaryArchives]) {
        if (![object isKindOfClass:NVMTLBinaryArchive.class]) continue;
        NVMTLBinaryArchive *a=object;
        NSArray *found;
        @synchronized (a) { found=a->_entries[_key]; }
        if (![found isEqualToArray:modules]) continue;
        _modules=found; _owner=a; _native=a->_cache;
        return YES;
    }
    if (_strict) return xe_archive_error(err,MTLBinaryArchiveErrorCompilationFailure,
        @"No matching pipeline in the supplied binary archives (MTLPipelineOptionFailOnBinaryArchiveMiss)");
    return YES;
}
- (BOOL)finish:(NSError **)err
{
    if (_record) return [_owner store:_modules key:_key error:err];
    if (_owner) xe_cache_consumed(_modules.count);
    return YES;
}
@end

@implementation NVMTLBinaryArchive
- (void)dealloc { xe_cache_destroy(_cache); }
- (id<MTLDevice>)device { return (id<MTLDevice>)gNVMTLMainDevice; }
- (NSString *)label { @synchronized (self) { return _label; } }
- (void)setLabel:(NSString *)l { @synchronized (self) { _label = [l copy]; } }
- (BOOL)store:(NSArray<NSData *> *)modules key:(NSString *)key error:(NSError **)err
{
    if (key.length!=64 || !modules.count || modules.count>2)
        return xe_archive_error(err,MTLBinaryArchiveErrorUnexpectedElement,@"Invalid pipeline record");
    NSUInteger bytes=0;
    for (NSData *m in modules) {
        if (!xe_archive_spirv(m)) return xe_archive_error(err,MTLBinaryArchiveErrorUnexpectedElement,@"Invalid SPIR-V module");
        bytes+=m.length;
    }
    @synchronized (self) {
        if (_entries[key]) return [_entries[key] isEqualToArray:modules] ||
            xe_archive_error(err,MTLBinaryArchiveErrorUnexpectedElement,@"Archive key conflict");
        if (_entries.count>=XeArchiveEntries || bytes>XeArchiveShaders-_bytes)
            return xe_archive_error(err,MTLBinaryArchiveErrorUnexpectedElement,@"Binary archive is full");
        _entries[key]=[[NSArray alloc] initWithArray:modules copyItems:YES];
        _bytes+=bytes;
    }
    return YES;
}
- (BOOL)addComputePipelineFunctionsWithDescriptor:(MTLComputePipelineDescriptor *)d error:(NSError **)err
{
    if (!d.computeFunction) return xe_archive_error(err,MTLBinaryArchiveErrorCompilationFailure,@"Missing compute function");
    return [(NVMTLDevice *)self.device xeCompute:d options:0 reflection:NULL record:self error:err]!=nil;
}
- (BOOL)addRenderPipelineFunctionsWithDescriptor:(MTLRenderPipelineDescriptor *)d error:(NSError **)err
{
    if (!d.vertexFunction) return xe_archive_error(err,MTLBinaryArchiveErrorCompilationFailure,@"Missing vertex function");
    return [(NVMTLDevice *)self.device xeRender:d options:0 record:self error:err]!=nil;
}
- (BOOL)addTileRenderPipelineFunctionsWithDescriptor:(MTLTileRenderPipelineDescriptor *)d error:(NSError **)err
{
    return xe_archive_error(err,MTLBinaryArchiveErrorCompilationFailure,@"Tile pipeline archival is unavailable");
}
- (BOOL)addMeshRenderPipelineFunctionsWithDescriptor:(MTLMeshRenderPipelineDescriptor *)d error:(NSError **)err
{
    return xe_archive_error(err,MTLBinaryArchiveErrorCompilationFailure,@"Mesh pipeline archival is unavailable");
}
- (BOOL)addLibraryWithDescriptor:(MTLStitchedLibraryDescriptor *)d error:(NSError **)err
{
    return xe_archive_error(err,MTLBinaryArchiveErrorCompilationFailure,@"Stitched library archival is unavailable");
}
- (BOOL)addFunctionWithDescriptor:(MTLFunctionDescriptor *)d library:(id<MTLLibrary>)lib error:(NSError **)err
{
    id fn=[lib newFunctionWithDescriptor:d error:err];
    if (![fn isKindOfClass:NVMTLFunction.class] || !((NVMTLFunction *)fn)->_spirv)
        return xe_archive_error(err,MTLBinaryArchiveErrorCompilationFailure,@"Missing translated function");
    NSArray *modules=@[((NVMTLFunction *)fn)->_spirv];
    return [self store:modules key:xe_archive_key(fn,modules) error:err];
}
- (BOOL)serializeToURL:(NSURL *)url error:(NSError **)err
{
    if (err) *err=nil;
    if (!url.isFileURL) return xe_archive_error(err,MTLBinaryArchiveErrorInvalidFile,@"Expected a file URL");
    NSDictionary *entries;
    @synchronized (self) { entries=[_entries copy]; }
    size_t size=0;
    void *raw=xe_cache_copy(_cache,&size);
    if (!raw) return xe_archive_error(err,MTLBinaryArchiveErrorInvalidFile,@"Failed to retrieve Vulkan cache data");
    NSData *cache=[NSData dataWithBytesNoCopy:raw length:size freeWhenDone:YES];
    NSDictionary *plist=@{@"format":@"NVMTLBinaryArchive",@"version":@(XeArchiveVersion),
        @"bindingABI":@(XeArchiveBindingABI),@"translator":@(gXlateTag),@"lowering":xe_archive_lowering(),
        @"driver":@(_driver),@"modules":entries,
        @"native":cache,@"checksum":xe_archive_checksum(entries,cache,_driver)};
    NSData *data=[NSPropertyListSerialization dataWithPropertyList:plist format:NSPropertyListBinaryFormat_v1_0 options:0 error:err];
    if (!data) return NO;
    if (data.length>XeArchiveFile) return xe_archive_error(err,MTLBinaryArchiveErrorInvalidFile,@"Archive size limit exceeded");
    return [data writeToURL:url options:NSDataWritingAtomic error:err];
}
@end

// A bounded snapshot of a local regular file. The parser never sees partial
// data from a writer replacing its archive atomically.
static NSData *xe_archive_file(NSURL *url)
{
    if (!url.isFileURL || !url.fileSystemRepresentation) return nil;
    int fd=open(url.fileSystemRepresentation,O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    if (fd<0) return nil;
    struct stat st;
    NSMutableData *data=nil;
    if (fstat(fd,&st)==0 && S_ISREG(st.st_mode) && st.st_size>=8 && st.st_size<=XeArchiveFile) {
        data=[NSMutableData dataWithLength:(NSUInteger)st.st_size];
        size_t pos=0;
        while (pos<data.length) {
            ssize_t n=read(fd,(uint8_t *)data.mutableBytes+pos,data.length-pos);
            if (n<0 && errno==EINTR) continue;
            if (n<=0) { data=nil; break; }
            pos+=(size_t)n;
        }
    }
    close(fd);
    return data.length>=8 && !memcmp(data.bytes,"bplist00",8) ? data : nil;
}

static BOOL xe_archive_read(NVMTLBinaryArchive *a, NSData *data)
{
    if (!data) return NO;
    NSDictionary *pl=[NSPropertyListSerialization propertyListWithData:data options:NSPropertyListImmutable format:NULL error:NULL];
    if (![pl isKindOfClass:NSDictionary.class] || ![pl[@"format"] isEqual:@"NVMTLBinaryArchive"] ||
        ![pl[@"version"] isEqual:@(XeArchiveVersion)] ||
        ![pl[@"bindingABI"] isEqual:@(XeArchiveBindingABI)] ||
        ![pl[@"translator"] isEqual:@(gXlateTag)] ||
        ![pl[@"lowering"] isEqual:xe_archive_lowering()]) return NO;
    NSDictionary *entries=pl[@"modules"];
    NSNumber *driver=pl[@"driver"];
    NSData *cache=pl[@"native"];
    NSString *checksum=pl[@"checksum"];
    if (![entries isKindOfClass:NSDictionary.class] || entries.count>XeArchiveEntries ||
        ![driver isKindOfClass:NSNumber.class] || ![driver isEqual:@(driver.unsignedIntValue)] ||
        ![cache isKindOfClass:NSData.class] || cache.length<32 || cache.length>(64u<<20) ||
        ![checksum isKindOfClass:NSString.class] || checksum.length!=64) return NO;
    for (NSString *key in entries) {
        NSArray *modules=entries[key];
        if (![key isKindOfClass:NSString.class] || ![modules isKindOfClass:NSArray.class] ||
            ![a store:modules key:key error:NULL]) return NO;
    }
    a->_driver=driver.unsignedIntValue;
    if (![checksum isEqual:xe_archive_checksum(entries,cache,a->_driver)]) return NO;
    a->_cache=xe_cache_new(cache.bytes,cache.length,&a->_driver);
    return a->_cache!=NULL;
}

id nvmtl_new_binary_archive(MTLBinaryArchiveDescriptor *d, NSError **err)
{
    if (err) *err=nil;
    // Finalize the same tag the SPIR-V cache uses before accepting even a
    // native-only archive. Reject stale records before calling into Vulkan.
    if (!nvmtl_xlate_ready() || !strcmp(gXlateTag,"untagged") || !strncmp(gXlateTag,"private-",8) ||
        !xe_archive_lowering()) {
        xe_archive_error(err,MTLBinaryArchiveErrorCompilationFailure,@"No persistent shader translator identity");
        return nil;
    }
    NVMTLBinaryArchive *a=[NVMTLBinaryArchive new]; a->_entries=[NSMutableDictionary new];
    if (d.url) {
        if (!xe_archive_read(a,xe_archive_file(d.url))) {
            xe_archive_error(err,MTLBinaryArchiveErrorInvalidFile,@"Unreadable, damaged or incompatible XeGfx binary archive");
            return nil;
        }
    } else {
        a->_cache=xe_cache_new(NULL,0,&a->_driver);
        if (!a->_cache) {
            xe_archive_error(err,MTLBinaryArchiveErrorCompilationFailure,@"Cannot create the Vulkan pipeline cache");
            return nil;
        }
    }
    return a;
}
