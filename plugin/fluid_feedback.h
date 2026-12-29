// Metal 4 feedback on Intel. The app owns an options instance and registers one-shot handlers.
// Never interpret an opaque object, a dispatcher or a C++ vector as a block.
#pragma once
#import <objc/message.h>
#import <objc/runtime.h>
#import <Metal/MTL4CommandQueue.h>
#include <string.h>
API_AVAILABLE(macos(26.0))
@interface NVMTL4Feedback : NSObject <MTL4CommitFeedback> {
@public
    NSError *_err;
    CFTimeInterval _t0, _t1;
    NSUInteger _left;
    dispatch_queue_t _queue;
    MTL4CommitFeedbackHandler _send;
}
- (void)xeStart:(CFTimeInterval)start end:(CFTimeInterval)end error:(NSError *)error;
@end
@implementation NVMTL4Feedback
- (NSError *)error { return _err; }
- (CFTimeInterval)GPUStartTime { return _t0; }
- (CFTimeInterval)GPUEndTime { return _t1; }
- (void)xeStart:(CFTimeInterval)start end:(CFTimeInterval)end error:(NSError *)error {
    MTL4CommitFeedbackHandler publish;
    @synchronized(self) {
        if (!_left) return;
        if (!_err && error) _err=error;
        if (start>0 && (!_t0 || start<_t0)) _t0=start;
        if (end>_t1) _t1=end;
        if (--_left) return;
        publish=_send; _send=nil;
    }
    // The final member hands off an immutable aggregate. No callbacks while holding a lock.
    if (publish) dispatch_async(_queue,^{ publish(self); });
}
@end
API_AVAILABLE(macos(26.0))
static MTL4CommitFeedbackHandler xe_feedback_legacy(id candidate) {
    if (!candidate) return nil;
    Class block=NSClassFromString(@"NSBlock");
    if (!block) return nil;
    if ([candidate isKindOfClass:block]) return [candidate copy];
    if (![candidate isKindOfClass:[NSArray class]]) return nil;
    NSArray *saved=[candidate copy];
    if (!saved.count) return nil;
    for (id item in saved) if (![item isKindOfClass:block]) return nil;
    return ^(id<MTL4CommitFeedback> result) {
        for (MTL4CommitFeedbackHandler handler in saved) handler(result);
    };
}
static inline BOOL xe_feedback_signature(Class cls, SEL selector, const char *abi) {
    Method m=cls ? class_getInstanceMethod(cls,selector) : NULL;
    const char *type=m ? method_getTypeEncoding(m) : NULL;
    return type && !strcmp(type,abi);
}
// The public registration API does not expose enumeration. For the observed Tahoe ABI, use
// the options object's own one-shot dispatch. The driver never reads the container's contents.
// The access to options is synchronous inside commit; as required by the SDK the application
// must serialize concurrent changes to a shared options instance.
API_AVAILABLE(macos(26.0))
static MTL4CommitFeedbackHandler xe_feedback_take(MTL4CommitOptions *options, BOOL enabled, int *status) {
    *status=0;
    if (!options) return nil;
    Class cls=[MTL4CommitOptions class];
    if (object_getClass(options)!=cls) { *status=-1; return nil; }
    SEL get=sel_registerName("commitFeedbackDispatch");
    SEL set=sel_registerName("setCommitFeedbackDispatch:");
    SEL run=sel_registerName("executeBlocksWithCommitFeedback:");
    if (xe_feedback_signature(cls,get,"@16@0:8")) {
        id owner=((id(*)(id,SEL))objc_msgSend)(options,get);
        if (!owner) return nil;
        if (!enabled) { *status=-2;return nil; }
        if (object_getClass(owner)!=NSClassFromString(@"_MTL4CommitFeedbackDispatch") ||
            !xe_feedback_signature(cls,set,"v24@0:8@16") ||
            !xe_feedback_signature(object_getClass(owner),run,"v24@0:8@16")) {
            *status=-1;return nil;
        }
        // ARC retains owner across the setter. Reusing options while this GPU work is pending
        // now creates a different delivery object, as proven by the grouped commit tests.
        ((void(*)(id,SEL,id))objc_msgSend)(options,set,nil);
        *status=1;
        return ^(id<MTL4CommitFeedback> result) {
            ((void(*)(id,SEL,id))objc_msgSend)(owner,run,result);
        };
    }
    // Older layouts handled by the existing adapter. Only declared object ivars are eligible,
    // and only a block or a copied all-block array may be delivered by this path.
    unsigned n=0;
    Ivar *vars=class_copyIvarList(cls,&n);
    MTL4CommitFeedbackHandler legacy=nil;
    for (unsigned i=0;i<n && !legacy;i++) {
        const char *name=ivar_getName(vars[i]),*type=ivar_getTypeEncoding(vars[i]);
        if (type && *type=='@' && name && (strstr(name,"andler")||strstr(name,"eedback")))
            legacy=xe_feedback_legacy(object_getIvar(options,vars[i]));
    }
    free(vars);
    *status=legacy ? 2 : -1;
    return legacy;
}
