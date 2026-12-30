// Test only. Compile the feedback and queue methods verbatim from the selected source.
// Hardware-facing Metal 3 command buffers are replaced by manually completed objects.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>
#import <objc/message.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#define nvlog(...) ((void)0)
// Host tests assume that this process is in the already-qualified ADL-P branch.
#define ACI_INC(...) ((void)0)

#if ARRAY_OPTIONS
// Only used for the unsafe historical classifier. This double has exactly the
// representation that the unmodified 0.3.1 code expects, never a system dispatcher.
@interface ACIArrayOptions : NSObject { NSMutableArray *_handlers; }
- (void)addFeedbackHandler:(MTL4CommitFeedbackHandler)handler;
@end
@implementation ACIArrayOptions
- (void)addFeedbackHandler:(MTL4CommitFeedbackHandler)handler {
    if (!_handlers) _handlers = [NSMutableArray new];
    [_handlers addObject:[handler copy]];
}
@end
#define MTL4CommitOptions ACIArrayOptions
@protocol ACIArrayQueue <NSObject>
- (void)commit:(const id<MTL4CommandBuffer> __unsafe_unretained [])items count:(NSUInteger)n;
- (void)commit:(const id<MTL4CommandBuffer> __unsafe_unretained [])items count:(NSUInteger)n options:(ACIArrayOptions *)o;
@end
#define MTL4CommandQueue ACIArrayQueue
#endif

@interface NVMTL4CommandBuffer : NSObject <MTL4CommandBuffer> {
@public
    id<MTLCommandBuffer> _u;
    BOOL _begun, _ended, _committed;
    NSMutableArray *_sets;
}
@end
@implementation NVMTL4CommandBuffer
@dynamic device, label;
- (void)endCommandBuffer { _ended = YES; }
// The real late binding and reservation order run in tools/tests/gpu/events.m.
- (id<MTLCommandBuffer>)nvmtlBindToQueue:(id<MTLCommandQueue>)queue {
    return _ended && !_committed ? _u : nil;
}
@end

#include "commit.inc"

#if CHECK_CLASSIFIER
int main(void) { @autoreleasepool {
    MTL4CommitOptions *o = [MTL4CommitOptions new];
    [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) { (void)f; }];
    NSArray *a = nvmtl_m4_feedback_handlers(o);
    if (a.count != 1) {
        printf("FAIL real options lookup: expected 1 item, got %lu\n", (unsigned long)a.count);
        return 1;
    }
    Class block = NSClassFromString(@"NSBlock");
    BOOL callable = block && [a[0] isKindOfClass:block];
    printf("%s real Metal options: result=%s callable_block=%d invoked=0\n",
           callable ? "PASS" : "FAIL", object_getClassName(a[0]), callable);
    return !callable;
}}
#else

@interface Pending : NSObject
@property (nonatomic) CFTimeInterval GPUStartTime, GPUEndTime;
@property (nonatomic, strong) NSError *error;
@property (nonatomic, copy) MTLCommandBufferHandler handler;
@property (nonatomic) unsigned committed;
@end
@implementation Pending
- (void)addCompletedHandler:(MTLCommandBufferHandler)handler { self.handler = handler; }
- (void)commit { self.committed++; }
- (void)useResidencySet:(id<MTLResidencySet>)set { (void)set; }
- (void)finish {
    MTLCommandBufferHandler handler = self.handler;
    self.handler = nil;
    if (handler) handler((id<MTLCommandBuffer>)self);
}
@end

static char queueTag;
static unsigned failures;
static void check(BOOL ok, const char *name) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) failures++;
}
static NVMTL4Queue *serial(void) {
    NVMTL4Queue *q = [NVMTL4Queue new];
    q->_fb = dispatch_queue_create("test.aci.feedback", DISPATCH_QUEUE_SERIAL);
    dispatch_queue_set_specific(q->_fb, &queueTag, &queueTag, NULL);
    return q;
}
static void drain(NVMTL4Queue *q) { dispatch_sync(q->_fb, ^{}); }
static Pending *pending(double start, double end, NSError *e) {
    Pending *p = [Pending new];
    p.GPUStartTime = start;
    p.GPUEndTime = end;
    p.error = e;
    return p;
}
static NVMTL4CommandBuffer *wrap(Pending *p) {
    NVMTL4CommandBuffer *cb = [NVMTL4CommandBuffer new];
    cb->_begun = YES;
    cb->_ended = YES;
    cb->_u = (id<MTLCommandBuffer>)p;
    return cb;
}
static void single(void) {
    NVMTL4Queue *q = serial();
    Pending *p = pending(3, 4, nil);
    NVMTL4CommandBuffer *c = wrap(p);
    c->_ended = NO;
    id<MTL4CommandBuffer> items[] = { c };
    MTL4CommitOptions *o = [MTL4CommitOptions new];
    __block unsigned calls = 0;
    __block BOOL valid = NO;
    [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) {
        calls++;
        valid = !f.error && f.GPUStartTime == 3 && f.GPUEndTime == 4 &&
                dispatch_get_specific(&queueTag) == &queueTag;
    }];
    [q commit:items count:1 options:o];
    drain(q);
    check(p.committed == 1 && c->_ended && c->_committed && !c->_u && !c->_begun && !calls,
          "single submit consumes recording without premature callback");
    [p finish];
    drain(q);
    check(calls == 1 && valid, "single successful callback uses the designated serial queue");
}
static void reverseError(void) {
    NVMTL4Queue *q = serial();
    NSError *error = [NSError errorWithDomain:@"test.gpu" code:42 userInfo:nil];
    Pending *p = pending(2, 10, error), *r = pending(7, 9, nil);
    id<MTL4CommandBuffer> items[] = { wrap(p), wrap(r) };
    MTL4CommitOptions *o = [MTL4CommitOptions new];
    __block id<MTL4CommitFeedback> result;
    __block unsigned calls = 0;
    [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) { calls++; result = f; }];
    [q commit:items count:2 options:o];
    [r finish];
    drain(q);
    check(calls == 0, "last array member completes first; no early feedback");
    [p finish];
    drain(q);
    check(calls == 1 && result.error == error, "failed first member is reflected exactly once");
    check(result.GPUStartTime == 2 && result.GPUEndTime == 10, "whole batch timing envelope");
}
static void reuse(void) {
    NVMTL4Queue *q = serial();
    Pending *p = pending(1, 2, nil), *r = pending(7, 8, nil);
    __block unsigned first = 0, second = 0, third = 0, bad = 0;
    @autoreleasepool {
        MTL4CommitOptions *o = [MTL4CommitOptions new];
        id<MTL4CommandBuffer> a[] = { wrap(p) }, b[] = { wrap(r) };
        [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) { first++; if (f.GPUStartTime != 1) bad++; }];
        [q commit:a count:1 options:o];
        [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) { second++; if (f.GPUStartTime != 7) bad++; }];
        [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) { third++; if (f.GPUEndTime != 8) bad++; }];
        [q commit:b count:1 options:o];
    }
    [r finish];
    drain(q);
    check(first == 0 && second == 1 && third == 1 && !bad, "later commit cannot consume earlier registrations");
    [p finish];
    drain(q);
    check(first == 1 && second == 1 && third == 1 && !bad,
          "options released in flight; registrations remain separate and one-shot");
}
static void missing(void) {
    NVMTL4Queue *q = serial();
    Pending *p = pending(3, 5, nil);
    id<MTL4CommandBuffer> a[] = { wrap(p), wrap(nil) };
    MTL4CommitOptions *o = [MTL4CommitOptions new];
    __block unsigned calls = 0;
    __block BOOL correct = NO;
    [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) {
        calls++;
        correct = f.error && f.GPUStartTime == 3 && f.GPUEndTime == 5;
    }];
    [q commit:a count:2 options:o];
    drain(q);
    check(p.committed == 1 && !calls, "empty tail does not finish a valid in-flight member");
    [p finish];
    drain(q);
    check(calls == 1 && correct, "ACI recovery: invalid tail gives one error after the valid member");
}
static void parallel(void) {
    enum { N = 64 };
    NVMTL4Queue *q = serial();
    NSMutableArray<Pending *> *build = [NSMutableArray new];
    id<MTL4CommandBuffer> items[N] = { nil };
    for (unsigned i = 0; i < N; i++) {
        Pending *p = pending(i + 1, i + 1.5, nil);
        [build addObject:p];
        items[i] = wrap(p);
    }
    NSArray<Pending *> *buffers = [build copy];
    MTL4CommitOptions *o = [MTL4CommitOptions new];
    __block unsigned calls = 0;
    __block BOOL valid = NO;
    [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) {
        calls++;
        valid = f.GPUStartTime == 1 && f.GPUEndTime == N + .5 && !f.error;
    }];
    [q commit:items count:N options:o];
    dispatch_apply(N - 1, dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^(size_t i) {
        @autoreleasepool { [buffers[i + 1] finish]; }
    });
    drain(q);
    check(!calls, "concurrent callbacks wait for one outstanding member");
    [buffers[0] finish];
    drain(q);
    check(calls == 1 && valid, "64-member batch publishes one complete interval");
}
static void lifetime(void) {
    NVMTL4Queue *q = serial();
    Pending *p = pending(1, 2, nil);
    __weak NSObject *weakSet;
    @autoreleasepool {
        NSObject *set = [NSObject new];
        weakSet = set;
        NVMTL4CommandBuffer *c = wrap(p);
        c->_sets = [NSMutableArray arrayWithObject:set];
        id<MTL4CommandBuffer> items[] = { c };
        [q commit:items count:1];
        [c->_sets removeAllObjects];
    }
    BOOL retained = weakSet != nil;
    @autoreleasepool { [p finish]; }
    drain(q);
    check(retained && !weakSet && p.committed == 1, "no-options path retains residency until completion only");
}
static void automaticQueue(void) {
    NVMTL4Queue *q = [NVMTL4Queue new];
    Pending *p = pending(1, 2, nil);
    id<MTL4CommandBuffer> items[] = { wrap(p) };
    MTL4CommitOptions *o = [MTL4CommitOptions new];
    dispatch_semaphore_t ready = dispatch_semaphore_create(0);
    [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) {
        if (f && !f.error && f.GPUEndTime == 2) dispatch_semaphore_signal(ready);
    }];
    [q commit:items count:1 options:o];
    [p finish];
    check(!dispatch_semaphore_wait(ready, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)),
          "default feedback queue delivers a completion");
}
int main(void) { @autoreleasepool {
#if ARRAY_OPTIONS
    puts("HOST only: controlled array-of-blocks options, manual MTL3 completions");
#else
    puts("HOST only: public Metal options, manual MTL3 completions");
#endif
    single(); reverseError(); reuse(); missing(); parallel(); lifetime(); automaticQueue();
    printf("queue_failures=%u\n", failures);
    return failures != 0;
}}
#endif
