// SPDX-License-Identifier: GPL-3.0-or-later
// Replay the device-abort selectors through actual native NSXPC, without a
// source subscription or device data. The old production receiver must abort.
#import "../../guest/cellular/native_service.m"
#include "ctprobe.h"

@interface CTRejectListener : NSObject
+ (id)anonymousListener;
@property(weak) id delegate;
@property(readonly) id endpoint;
- (void)resume;
- (void)invalidate;
@end
@interface CTRejectConnection : IDCTConnection
- (id)initWithListenerEndpoint:(id)endpoint;
@end
@interface CTRejectProxy : NSObject
- (void)getSubscriptionInfo:(void (^)(id, NSError *))reply;
- (void)getStewieSupport:(void (^)(id, NSError *))reply;
- (void)getSIMStatus:(id)context completion:(void (^)(id, NSError *))reply;
- (void)getDescriptorsForDomain:(NSInteger)domain completion:(void (^)(id, NSError *))reply;
@end

@interface CTRejectService : IDroidCTService
@end
@implementation CTRejectService
- (void)doesNotRecognizeSelector:(SEL)selector {
  printf("ctreject unrecognized_selector=%s\n", sel_getName(selector));
  [super doesNotRecognizeSelector:selector];
}
@end

#define CHECK(c) do { if (!(c)) { printf("ctreject failed: %s\n", #c); return 1; } } while (0)
static BOOL wait_for(dispatch_semaphore_t signal) {
  return !dispatch_semaphore_wait(signal, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC));
}

int main(int argc, char **argv) {
  if (ct_begin()) return 70;
  if (argc != 2 || (strcmp(argv[1], "subscription") && strcmp(argv[1], "stewie") &&
                    strcmp(argv[1], "unsupported"))) return 64;
  @autoreleasepool {
    CHECK([IDroidCTService available]);
    CTRejectService *owner = [CTRejectService new];
    CTRejectListener *listener = [(id)NSClassFromString(@"NSXPCListener") anonymousListener];
    listener.delegate = owner;
    [listener resume];
    CTRejectConnection *peer = [(id)[NSClassFromString(@"NSXPCConnection") alloc]
        initWithListenerEndpoint:listener.endpoint];
    peer.remoteObjectInterface = [(id)NSClassFromString(@"NSXPCInterface")
        interfaceWithProtocol:NSProtocolFromString(@"CTXPCServiceInterface")];
    [peer resume];
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block BOOL transportError = NO, replyReceived = NO;
    __block id result;
    __block NSError *failure;
    CTRejectProxy *proxy = [peer remoteObjectProxyWithErrorHandler:^(NSError *error) {
      transportError = error != nil;
      dispatch_semaphore_signal(done);
    }];
    void (^reply)(id, NSError *) = ^(id value, NSError *error) {
      replyReceived = YES; result = value; failure = error;
      dispatch_semaphore_signal(done);
    };
    if (!strcmp(argv[1], "subscription")) [proxy getSubscriptionInfo:reply];
    else if (!strcmp(argv[1], "stewie")) [proxy getStewieSupport:reply];
    else [proxy getSIMStatus:nil completion:reply];
    CHECK(wait_for(done));
    if (!strcmp(argv[1], "unsupported")) {
      CHECK(transportError && !replyReceived);
    } else {
      CHECK(!transportError && replyReceived && !result &&
            [failure.domain isEqual:NSPOSIXErrorDomain] &&
            failure.code == (!strcmp(argv[1], "subscription") ? ENODATA : ENOTSUP));
    }
    // A rejected call must not kill the owner or poison a different client.
    CTRejectConnection *survivor = [(id)[NSClassFromString(@"NSXPCConnection") alloc]
        initWithListenerEndpoint:listener.endpoint];
    survivor.remoteObjectInterface = peer.remoteObjectInterface;
    [survivor resume];
    transportError = replyReceived = NO;
    CTRejectProxy *other = [survivor remoteObjectProxyWithErrorHandler:^(NSError *error) {
      transportError = error != nil; dispatch_semaphore_signal(done);
    }];
    [other getDescriptorsForDomain:1 completion:reply];
    CHECK(wait_for(done) && !transportError && replyReceived && !result &&
          [failure.domain isEqual:NSPOSIXErrorDomain] && failure.code == ENODATA);
    printf("ctreject mode=%s honest_error=1 owner_alive=1\n", argv[1]);
    [survivor invalidate];
    [peer invalidate];
    [listener invalidate];
    puts("done");
  }
  return 0;
}
