// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic classes and transport only. No Apple account, assets or external service.
#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <atomic>
#include <climits>
#include <initializer_list>
static const char *fixtureProcessName = "AppStore";
static const char *fixture_getprogname(void) { return fixtureProcessName; }
#define ONEIOS_APPLEID_TEST 1
#define getprogname fixture_getprogname
#include ONEIOS_APPLEID_SOURCE
#undef getprogname

static void require(bool ok, const char *message) {
    if (!ok) { fprintf(stderr, "FAIL %s\n", message); exit(1); }
}
static std::atomic<unsigned> requests{0}, nativeCalls{0};
static dispatch_semaphore_t started, releaseReply;
static NSString *scenario;
static NSObject *nativeReply;
static NSError *transportError;
static id expectedNativeData;
static NSInteger expectedNativeType;
static NSData *input(void) { return [@"synthetic-request" dataUsingEncoding:NSUTF8StringEncoding]; }
static NSData *reply(void) { return [@"fixture-only" dataUsingEncoding:NSUTF8StringEncoding]; }

static void checkReentrantCompletion(void) {
    if (![scenario containsString:@"reentrant"]) return;
    // A native continuation can synchronously wait for another request on the
    // shared session. Do not occupy that session's serial completion queue.
    dispatch_semaphore_t completed = dispatch_semaphore_create(0);
    __block NSData *nestedResult;
    __block NSError *nestedError;
    __block unsigned finishes = 0;
    oneios_sapd_sign_async(input(), 20, ^(NSData *signature, NSError *error) {
        nestedResult = signature;
        nestedError = error;
        ++finishes;
        dispatch_semaphore_signal(completed);
    });
    dispatch_semaphore_signal(releaseReply);
    require(dispatch_semaphore_wait(completed, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC)) == 0,
            "REGRESSION reentrant Promise finish blocks SAP HTTP completion");
    require(finishes == 1, "reentrant HTTP completion repeated");
    if ([scenario hasSuffix:@"error"])
        require(nestedResult == nil && nestedError == transportError, "reentrant error changed");
    else
        require([nestedResult isEqual:reply()] && nestedError == nil, "reentrant result changed");
}

@interface AMSPromise : NSObject
@property(atomic) unsigned finishes;
@property(atomic, strong) id result;
@property(atomic, strong) NSError *error;
@property(nonatomic, strong) dispatch_semaphore_t done;
- (id)thenWithBlock:(id (^)(id))block;
@end
@implementation AMSPromise
- (id)init { self = [super init]; if (self) _done = dispatch_semaphore_create(0); return self; }
- (id)thenWithBlock:(id (^)(id))block { (void)block; return self; }
@end
@interface FixtureMutable : AMSPromise
- (BOOL)finishWithResult:(id)result;
- (BOOL)finishWithError:(NSError *)error;
@end
@implementation FixtureMutable
- (BOOL)finishWithResult:(id)result {
    if ([scenario isEqual:@"trace-rejected-finish"]) { dispatch_semaphore_signal(self.done); return NO; }
    checkReentrantCompletion();
    @synchronized(self) { if (self.finishes) return NO; self.result = result; self.finishes++; }
    dispatch_semaphore_signal(self.done); return YES;
}
- (BOOL)finishWithError:(NSError *)error {
    checkReentrantCompletion();
    @synchronized(self) { if (self.finishes) return NO; self.error = error; self.finishes++; }
    dispatch_semaphore_signal(self.done); return YES;
}
@end

@interface FixtureProtocol : NSURLProtocol
@end
@implementation FixtureProtocol
+ (BOOL)canInitWithRequest:(NSURLRequest *)request { return [request.URL.scheme isEqual:@"mescal-fixture"]; }
+ (NSURLRequest *)canonicalRequestForRequest:(NSURLRequest *)request { return request; }
- (void)startLoading {
    require([self.request.HTTPMethod isEqual:@"POST"], "HTTP method changed");
    NSData *body = self.request.HTTPBody;
    if (!body && self.request.HTTPBodyStream) {
        NSInputStream *stream = self.request.HTTPBodyStream;
        NSMutableData *collected = [NSMutableData data];
        [stream open];
        uint8_t bytes[64];
        NSInteger count;
        while ((count = [stream read:bytes maxLength:sizeof(bytes)]) > 0) {
            require(collected.length + (NSUInteger)count <= input().length, "unexpected extra fixture bytes");
            [collected appendBytes:bytes length:(NSUInteger)count];
        }
        require(count == 0 && stream.streamError == nil, "fixture body stream failed");
        [stream close];
        body = collected;
    }
    require([body isEqual:input()], "HTTP request bytes changed");
    require([[self.request valueForHTTPHeaderField:@"Content-Type"] isEqual:@"application/octet-stream"], "HTTP content type changed");
    require(self.request.timeoutInterval == 20.0, "HTTP request is not bounded");
    requests++;
    dispatch_semaphore_signal(started);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
        require(dispatch_semaphore_wait(releaseReply, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0, "test release timed out");
        if ([scenario hasSuffix:@"error"]) {
            [self.client URLProtocol:self didFailWithError:transportError];
            return;
        }
        NSInteger status = [scenario hasSuffix:@"http-503"] ? 503 : 200;
        NSHTTPURLResponse *response = [[NSHTTPURLResponse alloc] initWithURL:self.request.URL statusCode:status HTTPVersion:@"HTTP/1.1" headerFields:@{}];
        [self.client URLProtocol:self didReceiveResponse:response cacheStoragePolicy:NSURLCacheStorageNotAllowed];
        if (![scenario hasSuffix:@"empty"]) [self.client URLProtocol:self didLoadData:reply()];
        [self.client URLProtocolDidFinishLoading:self];
    });
}
- (void)stopLoading {}
@end

static IMP originalConfiguration;
static id fixtureConfiguration(id self, SEL selector) {
    auto original = reinterpret_cast<id (*)(id, SEL)>(originalConfiguration);
    NSURLSessionConfiguration *configuration = original(self, selector);
    configuration.protocolClasses = @[FixtureProtocol.class];
    return configuration;
}

static id nativeSession(id self, SEL selector, id data, id bag) {
    require(self != nil && selector == sel_registerName("signData:bag:") && data == expectedNativeData && bag == nativeReply, "native session arguments changed");
    nativeCalls++; return nativeReply;
}
static id nativeClass(id self, SEL selector, id data, NSInteger type, id bag) {
    require(self != nil && selector == sel_registerName("signaturePromiseFromData:type:bag:") && data == expectedNativeData && type == expectedNativeType && bag == nativeReply, "native class arguments changed");
    nativeCalls++; return nativeReply;
}
static void wrongFinish(id self, SEL selector, id value) { (void)self; (void)selector; (void)value; }
static Class sessionClass, mescalClass;
static void registerClasses(void) {
    if (![scenario isEqual:@"missing-promise"]) {
        Class promise = objc_allocateClassPair(FixtureMutable.class, "AMSMutablePromise", 0);
        require(promise != Nil, "promise registration failed");
        if ([scenario isEqual:@"bad-promise"])
            class_addMethod(promise, @selector(finishWithResult:), (IMP)wrongFinish, "v@:@");
        objc_registerClassPair(promise);
    }
    sessionClass = objc_allocateClassPair(NSObject.class, "AMSMescalSession", 0);
    class_addMethod(sessionClass, sel_registerName("signData:bag:"), (IMP)nativeSession,
                    [scenario isEqual:@"bad-session-abi"] ? "v@:@@" : "@@:@@");
    objc_registerClassPair(sessionClass);
    mescalClass = objc_allocateClassPair(NSObject.class, "AMSMescal", 0);
    class_addMethod(object_getClass(mescalClass), sel_registerName("signaturePromiseFromData:type:bag:"),
                    (IMP)nativeClass, [scenario isEqual:@"bad-type-abi"] ? "@@:@i@" : "@@:@q@");
    objc_registerClassPair(mescalClass);
}
static id callSession(id data) {
    expectedNativeData = data;
    id session = [[sessionClass alloc] init];
    return ((id (*)(id, SEL, id, id))objc_msgSend)(session, sel_registerName("signData:bag:"), data, nativeReply);
}
static id callClass(id data, NSInteger type) {
    expectedNativeData = data; expectedNativeType = type;
    return ((id (*)(id, SEL, id, NSInteger, id))objc_msgSend)((id)mescalClass,
        sel_registerName("signaturePromiseFromData:type:bag:"), data, type, nativeReply);
}

@interface FixtureTask : NSObject
@property(nonatomic, copy) void (^completion)(NSData *, NSURLResponse *, NSError *);
- (void)resume;
@end
@implementation FixtureTask
- (void)resume {
    NSHTTPURLResponse *response = [[NSHTTPURLResponse alloc] initWithURL:[NSURL URLWithString:@"http://127.0.0.1/sign"] statusCode:200 HTTPVersion:@"HTTP/1.1" headerFields:@{}];
    self.completion(reply(), response, transportError);
}
@end
static id partialTask(id self, SEL selector, id request, void (^completion)(NSData *, NSURLResponse *, NSError *)) {
    (void)self; (void)selector; (void)request;
    FixtureTask *task = [FixtureTask new]; task.completion = completion; return task;
}
static void partialError(void) {
    // A completion tuple is legal even if partial data/headers accompany an error.
    id session = oneios_sapd_session();
    class_replaceMethod(object_getClass(session), @selector(dataTaskWithRequest:completionHandler:),
                        (IMP)partialTask, "@@:@@?");
    __block BOOL completed = NO;
    oneios_sapd_sign_async(input(), 20, ^(NSData *signature, NSError *error) {
        require(signature == nil && error == transportError, "REGRESSION partial response accepted despite transport error");
        completed = YES;
    });
    require(completed, "completion missing");
}

int main(int argc, char **argv) {
    @autoreleasepool {
        require(argc == 2, "one scenario required");
        scenario = [NSString stringWithUTF8String:argv[1]];
        BOOL trace = [scenario containsString:@"trace-"] && ![scenario isEqual:@"trace-disabled"];
        if (trace) setenv("OS_ACTIVITY_DT_MODE", "1", 1); else unsetenv("OS_ACTIVITY_DT_MODE");
        if ([scenario isEqual:@"trace-music-success"]) fixtureProcessName = "Music";
        if ([scenario isEqual:@"trace-excluded-role"]) fixtureProcessName = "unrelated-fixture";
        nativeReply = [NSObject new];
        transportError = [NSError errorWithDomain:([scenario isEqual:@"trace-unknown-error"] ? @"fixture.private.domain" : NSURLErrorDomain)
                                             code:([scenario isEqual:@"trace-cancel-error"] ? NSURLErrorCancelled : NSURLErrorTimedOut)
                                         userInfo:@{NSLocalizedDescriptionKey: @"fixture-private-description", @"fixture-private-key": @"fixture-private-value"}];
        started = dispatch_semaphore_create(0); releaseReply = dispatch_semaphore_create(0);
        setenv("ONEIOS_SAPD_URL", "mescal-fixture://sapd/sign", 1);
        [NSURLProtocol registerClass:FixtureProtocol.class];
        Method factory = class_getClassMethod(NSURLSessionConfiguration.class, @selector(ephemeralSessionConfiguration));
        originalConfiguration = method_setImplementation(factory, (IMP)fixtureConfiguration);
        if ([scenario isEqual:@"music-role"]) {
            require(oneios_appleid_roles_for_process("Music") == (1u << 4), "REGRESSION Music has no mescal-only role");
            require(oneios_appleid_roles_for_process("MusicWidgets") == kOneiOSAppleIDRoleNone, "unrequested process gained a role");
            require((oneios_appleid_roles_for_process("AppStore") & kOneiOSAppleIDRoleStore) != 0, "existing store role lost");
            puts("PASS music-role"); return 0;
        }
        if ([scenario isEqual:@"partial-error"]) { partialError(); puts("PASS partial-error"); return 0; }
        if ([scenario isEqual:@"late-load"]) oneios_appleid_activate_store_signing(Nil, NULL);
        registerClasses();
        NSError *activationError = nil;
        BOOL activated = oneios_appleid_activate_store_signing(Nil, &activationError);
        if ([scenario isEqual:@"bad-session-abi"] || [scenario isEqual:@"bad-type-abi"]) {
            require(!activated && activationError != nil, "changed ABI not reported");
            Method m = [scenario isEqual:@"bad-session-abi"]
                ? class_getInstanceMethod(sessionClass, sel_registerName("signData:bag:"))
                : class_getClassMethod(mescalClass, sel_registerName("signaturePromiseFromData:type:bag:"));
            require(method_getImplementation(m) == ([scenario isEqual:@"bad-session-abi"] ? (IMP)nativeSession : (IMP)nativeClass), "incompatible method replaced");
        } else require(activated, "valid activation failed");
        if ([scenario hasSuffix:@"invalid-input"]) {
            for (id value in @[[NSNull null], @"not-data", [NSData data], [NSMutableData dataWithLength:(1 << 20) + 1]]) {
                require(callSession(value) == nativeReply && callClass(value, 1) == nativeReply, "invalid input was not forwarded");
            }
            require(callSession(nil) == nativeReply && callClass(nil, 1) == nativeReply, "nil input was not forwarded");
            require(requests == 0 && nativeCalls == 10, "invalid input started signing");
        } else if ([scenario hasSuffix:@"unknown-type"]) {
            for (NSInteger type : {0L, 2L, LONG_MIN, LONG_MAX}) require(callClass(input(), type) == nativeReply, "unknown mode changed");
            require(requests == 0 && nativeCalls == 4, "unknown mode started signing");
        } else if ([scenario isEqual:@"missing-promise"] || [scenario isEqual:@"bad-promise"]) {
            require(callSession(input()) == nativeReply && callClass(input(), 1) == nativeReply, "unusable promise changed native path");
            require(requests == 0 && nativeCalls == 2, "unusable promise started signing");
        } else if ([scenario isEqual:@"trace-budget"] || [scenario isEqual:@"trace-concurrent"]) {
            unsigned count = [scenario isEqual:@"trace-budget"] ? 70 : 4;
            NSMutableArray *promises = [NSMutableArray array];
            for (unsigned i = 0; i < count; ++i) {
                AMSPromise *promise = callSession(input());
                require([promise isKindOfClass:AMSPromise.class], "missing budget/concurrent Promise");
                [promises addObject:promise];
            }
            for (unsigned i = 0; i < count; ++i) {
                require(dispatch_semaphore_wait(started, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) == 0, "batch request never started");
                dispatch_semaphore_signal(releaseReply);
            }
            for (AMSPromise *promise in promises) {
                require(dispatch_semaphore_wait(promise.done, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) == 0, "batch completion missing");
                require(promise.finishes == 1 && [promise.result isEqual:reply()] && promise.error == nil, "batch result changed");
            }
            require(requests == count && nativeCalls == 0, "batch request count changed");
        } else {
            IMP first = class_getMethodImplementation(sessionClass, sel_registerName("signData:bag:"));
            oneios_appleid_activate_store_signing(Nil, NULL);
            require(first == class_getMethodImplementation(sessionClass, sel_registerName("signData:bag:")), "duplicate activation changed implementation");
            BOOL useClass = [scenario hasPrefix:@"class-"] || [scenario isEqual:@"bad-session-abi"];
            id result = useClass ? callClass(input(), 1) : callSession(input());
            require([result isKindOfClass:AMSPromise.class], "REGRESSION missing mutable Promise consumer");
            AMSPromise *promise = result;
            require(promise.finishes == 0, "request blocked until completion");
            require(dispatch_semaphore_wait(started, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) == 0, "request never started");
            require(promise.finishes == 0 && requests == 1 && nativeCalls == 0, "request was not asynchronous or repeated");
            dispatch_semaphore_signal(releaseReply);
            require(dispatch_semaphore_wait(promise.done, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) == 0, "Promise never completed");
            require(promise.finishes == ([scenario isEqual:@"trace-rejected-finish"] ? 0 : 1) && nativeCalls == 0, "completion fell back to native signing");
            require(requests == ([scenario containsString:@"reentrant"] ? 2 : 1), "unexpected completion request count");
            if ([scenario hasSuffix:@"error"]) require(promise.error.code == transportError.code && [promise.error.domain isEqual:transportError.domain] && promise.result == nil, "native error domain/code lost");
            else if ([scenario hasSuffix:@"empty"] || [scenario hasSuffix:@"http-503"])
                require(promise.result == nil && promise.error != nil && promise.error.code == ([scenario hasSuffix:@"empty"] ? 200 : 503), "HTTP failure completed successfully");
            else if ([scenario isEqual:@"trace-rejected-finish"])
                require(promise.result == nil && promise.error == nil, "rejected finish changed Promise");
            else require([promise.result isEqual:reply()] && promise.error == nil, "successful fixture bytes not delivered");
        }
        // NSURLSession runs completions on this queue. Drain it so trace-after-finish
        // is observed without sleeps or a race against the fixture's done signal.
        [oneios_sapd_session().delegateQueue waitUntilAllOperationsAreFinished];
        printf("PASS %s\n", argv[1]);
    }
    return 0;
}
