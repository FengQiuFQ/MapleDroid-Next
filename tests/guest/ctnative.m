// SPDX-License-Identifier: GPL-3.0-or-later
// Selected public interface names: tiann/iDroid #2419, 30eb288d,
// guest/telephony/ct_xpc_service.m. Query runtime declarations, not device data.
// This does not register a service, construct a SIM or contact a radio.
#import <Foundation/Foundation.h>
#import <CoreTelephony/CTTelephonyNetworkInfo.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <TargetConditionals.h>
#include <errno.h>
#include "ctprobe.h"

// Foundation publishes these methods on macOS; they are runtime-only on iOS.
// Use our declarations for the selected ABI, not a replacement Foundation class.
@interface CTTestInterface : NSObject
+ (id)interfaceWithProtocol:(Protocol *)protocol;
@end
@interface CTTestConnection : NSObject
@property(strong) id exportedInterface;
@property(strong) id exportedObject;
- (id)initWithListenerEndpoint:(id)endpoint;
- (void)resume;
- (void)invalidate;
@end
@interface CTTestListener : NSObject
+ (id)anonymousListener;
@property(weak) id delegate;
@property(readonly) id endpoint;
- (void)resume;
- (void)invalidate;
@end
@interface CTTestClient : NSObject
- (instancetype)initWithQueue:(dispatch_queue_t)queue;
- (void)getInternetDataStatus:(void (^)(id, NSError *))completion;
- (void)copyRadioAccessTechnology:(id)context completion:(void (^)(NSString *, NSError *))completion;
@end

static id local_endpoint;
static IMP original_connect;
static IMP original_connect_simple;
static unsigned redirects;

// Redirect only the native consumer in this isolated test process. No launchd
// registration, system service replacement or fixture reaches a production job.
typedef id (*CTInit)(id, SEL, id, NSUInteger) __attribute__((ns_returns_retained));
static id local_connect(id self, SEL selector, NSString *name, NSUInteger options)
    __attribute__((ns_returns_retained));
static id local_connect(id self, SEL selector, NSString *name, NSUInteger options) {
  if ([name isEqualToString:@"com.apple.commcenter.coretelephony.xpc"]) {
    @synchronized(local_endpoint) { ++redirects; }
    return [(CTTestConnection *)self initWithListenerEndpoint:local_endpoint];
  }
  return ((CTInit)original_connect)(self, selector, name, options);
}
typedef id (*CTInitSimple)(id, SEL, id) __attribute__((ns_returns_retained));
static id local_connect_simple(id self, SEL selector, NSString *name)
    __attribute__((ns_returns_retained));
static id local_connect_simple(id self, SEL selector, NSString *name) {
  if ([name isEqualToString:@"com.apple.commcenter.coretelephony.xpc"]) {
    @synchronized(local_endpoint) { ++redirects; }
    return [(CTTestConnection *)self initWithListenerEndpoint:local_endpoint];
  }
  return ((CTInitSimple)original_connect_simple)(self, selector, name);
}

@interface CTMissingContext : NSObject
@property(strong) Protocol *serviceProtocol;
@property(strong) NSMutableArray *peers;
@property unsigned reads;
@property unsigned descriptorRequests;
@property unsigned notificationRequests;
@property unsigned dataRequests;
@property unsigned dataWithContext;
@property unsigned requestEnvelopes;
@property unsigned radioRequests;
@property unsigned radioWithContext;
@property unsigned unsupported;
@end

@implementation CTMissingContext
- (BOOL)listener:(id)listener shouldAcceptNewConnection:(CTTestConnection *)peer {
  (void)listener;
  peer.exportedInterface = [(id)NSClassFromString(@"NSXPCInterface") interfaceWithProtocol:self.serviceProtocol];
  peer.exportedObject = self;
  @synchronized(self) { [self.peers addObject:peer]; }
  [peer resume];
  return YES;
}
- (void)contextUnavailable:(void (^)(id, NSError *))reply {
  @synchronized(self) { ++self.reads; }
  reply(nil, [NSError errorWithDomain:NSPOSIXErrorDomain code:ENODATA userInfo:nil]);
}
- (void)getDescriptorsForDomain:(NSInteger)domain completion:(void (^)(id, NSError *))reply {
  // The installed firmware asks this before requesting a data context. Keep
  // the missing mapping explicit instead of manufacturing a descriptor.
  @synchronized(self) { ++self.descriptorRequests; }
  printf("ctnative descriptor_domain=%ld reply=missing_mapping\n", (long)domain);
  reply(nil, [NSError errorWithDomain:NSPOSIXErrorDomain code:ENODATA userInfo:nil]);
}
- (void)getCurrentDataSubscriptionContext:(void (^)(id, NSError *))reply {
  [self contextUnavailable:reply];
}
- (void)getSubscriptionInfo:(void (^)(id, NSError *))reply {
  [self contextUnavailable:reply];
}
- (void)getActiveContexts:(void (^)(id, NSError *))reply {
  [self contextUnavailable:reply];
}
- (void)registerForNotifications:(NSArray *)events completion:(void (^)(NSError *))reply {
  (void)events;
  @synchronized(self) { ++self.notificationRequests; }
  reply([NSError errorWithDomain:NSPOSIXErrorDomain code:ENOTSUP userInfo:nil]);
}
- (void)getDataStatus:(id)context completion:(void (^)(id, NSError *))reply {
  // Record presence, never inspect a descriptor or identifier. This error
  // distinguishes a missing source mapping from a successful empty status.
  @synchronized(self) {
    ++self.dataRequests;
    self.dataWithContext += context != nil;
  }
  reply(nil, [NSError errorWithDomain:NSPOSIXErrorDomain code:ENODATA userInfo:nil]);
}
- (void)copyRadioAccessTechnology:(id)context completion:(void (^)(NSString *, NSError *))reply {
  @synchronized(self) {
    ++self.radioRequests;
    self.radioWithContext += context != nil;
  }
  reply(nil, [NSError errorWithDomain:NSPOSIXErrorDomain code:ENODATA userInfo:nil]);
}
- (void)sendRequest:(id)request completionHandler:(void (^)(id, NSError *))reply {
  // The native client may use its own typed request envelope. Dispatch that
  // through the runtime's public method shape, not a copied request payload.
  SEL selector = NSSelectorFromString(@"performRequestWithHandler:completionHandler:");
  NSMethodSignature *sig = [request methodSignatureForSelector:selector];
  @synchronized(self) { ++self.requestEnvelopes; }
  if (sig.numberOfArguments != 4 || strcmp(sig.methodReturnType, "v") ||
      strcmp([sig getArgumentTypeAtIndex:2], "@") ||
      strcmp([sig getArgumentTypeAtIndex:3], "@?")) {
    reply(nil, [NSError errorWithDomain:NSPOSIXErrorDomain code:ENOTSUP userInfo:nil]);
    return;
  }
  ((void (*)(id, SEL, id, id))objc_msgSend)(request, selector, self, reply);
}
- (void)doesNotRecognizeSelector:(SEL)selector {
  // Selector names only. Never print invocation arguments, descriptions or data.
  @synchronized(self) { ++self.unsupported; }
  printf("ctnative unsupported_selector=%s\n", sel_getName(selector));
  [super doesNotRecognizeSelector:selector];
}
@end

static BOOL native_data_boundary(CTMissingContext *owner);
static BOOL native_radio_boundary(CTMissingContext *owner);

static BOOL native_context_boundary(Protocol *protocol, const char *mode) {
  Class connection = NSClassFromString(@"NSXPCConnection");
  SEL selector = NSSelectorFromString(@"initWithMachServiceName:options:");
  Method constructor = class_getInstanceMethod(connection, selector);
  Method simple = class_getInstanceMethod(connection, NSSelectorFromString(@"initWithMachServiceName:"));
  CTTestListener *listener = [(id)NSClassFromString(@"NSXPCListener") anonymousListener];
  if (!constructor || !listener) return NO;
  CTMissingContext *owner = [CTMissingContext new];
  owner.serviceProtocol = protocol;
  owner.peers = [NSMutableArray new];
  listener.delegate = owner;
  local_endpoint = listener.endpoint;
  [listener resume];
  original_connect = method_setImplementation(constructor, (IMP)local_connect);
  if (simple) original_connect_simple = method_setImplementation(simple, (IMP)local_connect_simple);
  BOOL empty = NO;
  BOOL data = NO;
  @try {
    if (!strcmp(mode, "data")) data = native_data_boundary(owner);
    else if (!strcmp(mode, "radio")) data = native_radio_boundary(owner);
    else {
      // Exercise the real SDK consumer, not a handcrafted NSXPC request. It must
      // observe an explicit source-mapping failure rather than a synthetic SIM.
      CTTelephonyNetworkInfo *info = [CTTelephonyNetworkInfo new];
      NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:1.0];
      for (;;) {
        @synchronized(owner) { if (owner.reads || owner.unsupported) break; }
        if (deadline.timeIntervalSinceNow <= 0) break;
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:deadline];
      }
      NSString *active = info.dataServiceIdentifier;
      NSDictionary *rats = info.serviceCurrentRadioAccessTechnology;
      empty = active.length == 0 && rats.count == 0;
      @synchronized(owner) { data = redirects && owner.descriptorRequests && empty; }
    }
  } @catch (id exception) {
    (void)exception;
    puts("ctnative consumer=exception");
  } @finally {
    method_setImplementation(constructor, original_connect);
    if (simple) method_setImplementation(simple, original_connect_simple);
    [listener invalidate];
    @synchronized(owner) {
      for (CTTestConnection *peer in owner.peers) [peer invalidate];
    }
  }
  BOOL reached = NO;
  @synchronized(owner) {
    printf("ctnative actual_consumer_redirects=%u descriptor_requests=%u context_requests=%u notification_requests=%u empty=%d unsupported=%u\n",
           redirects, owner.descriptorRequests, owner.reads, owner.notificationRequests, empty,
           owner.unsupported);
    reached = data && !owner.unsupported;
  }
  local_endpoint = nil;
  return reached;
}

static BOOL native_data_boundary(CTMissingContext *owner) {
  Class clientClass = NSClassFromString(@"CoreTelephonyClient");
  SEL selector = @selector(getInternetDataStatus:);
  Method getter = class_getInstanceMethod(clientClass, selector);
  NSMethodSignature *sig = getter ?
      [NSMethodSignature signatureWithObjCTypes:method_getTypeEncoding(getter)] : nil;
  printf("ctnative client_selector=getInternetDataStatus: encoding=%s\n",
         getter ? method_getTypeEncoding(getter) : "absent");
  if (!sig || sig.numberOfArguments != 3 || strcmp(sig.methodReturnType, "v") ||
      strcmp([sig getArgumentTypeAtIndex:2], "@?")) return NO;
  dispatch_queue_t queue = dispatch_queue_create("dev.idroid.tests.ctdata", NULL);
  CTTestClient *client = [(CTTestClient *)[clientClass alloc] initWithQueue:queue];
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  __block BOOL missing = NO, noDevice = NO;
  [client getInternetDataStatus:^(id status, NSError *error) {
    missing = !status && [error.domain isEqualToString:NSPOSIXErrorDomain] && error.code == ENODATA;
    noDevice = !status && [error.domain isEqualToString:NSPOSIXErrorDomain] && error.code == ENODEV;
    printf("ctnative data_callback status_present=%d error_present=%d posix=%d cocoa=%d error_code=%ld\n",
           status != nil, error != nil, [error.domain isEqualToString:NSPOSIXErrorDomain],
           [error.domain isEqualToString:NSCocoaErrorDomain], (long)error.code);
    dispatch_semaphore_signal(done);
  }];
  if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC))) return NO;
  @synchronized(owner) {
    printf("ctnative actual_data_requests=%u context_present=%u envelopes=%u missing_mapping_error=%d\n",
           owner.dataRequests, owner.dataWithContext, owner.requestEnvelopes, missing);
    // The installed guest can reject this device-level query before sending
    // anything, even with a working anonymous connection. Lock down that
    // observed boundary; a callback is not evidence of service consumption.
    BOOL rejected = noDevice && redirects && !owner.dataRequests && !owner.reads &&
                    !owner.descriptorRequests && !owner.notificationRequests && !owner.requestEnvelopes;
    BOOL reached = owner.dataRequests && missing;
    printf("ctnative data_boundary=%s native_read=unproven\n",
           reached ? "service_missing_mapping" : rejected ? "client_no_device" : "unexpected");
    return !owner.unsupported && (reached || rejected);
  }
}

static BOOL native_radio_boundary(CTMissingContext *owner) {
  Class clientClass = NSClassFromString(@"CoreTelephonyClient");
  SEL selector = @selector(copyRadioAccessTechnology:completion:);
  Method getter = class_getInstanceMethod(clientClass, selector);
  NSMethodSignature *sig = getter ?
      [NSMethodSignature signatureWithObjCTypes:method_getTypeEncoding(getter)] : nil;
  printf("ctnative client_selector=copyRadioAccessTechnology:completion: encoding=%s\n",
         getter ? method_getTypeEncoding(getter) : "absent");
  if (!sig || sig.numberOfArguments != 4 || strcmp(sig.methodReturnType, "v") ||
      strcmp([sig getArgumentTypeAtIndex:2], "@") ||
      strcmp([sig getArgumentTypeAtIndex:3], "@?")) return NO;
  dispatch_queue_t queue = dispatch_queue_create("dev.idroid.tests.ctrat", NULL);
  CTTestClient *client = [(CTTestClient *)[clientClass alloc] initWithQueue:queue];
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  __block BOOL empty = NO, missing = NO;
  [client copyRadioAccessTechnology:nil completion:^(NSString *rat, NSError *error) {
    empty = !rat && error != nil;
    missing = [error.domain isEqualToString:NSPOSIXErrorDomain] && error.code == ENODATA;
    dispatch_semaphore_signal(done);
  }];
  if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC))) return NO;
  @synchronized(owner) {
    printf("ctnative actual_radio_requests=%u context_present=%u unscoped_rejected=%d missing_mapping_error=%d\n",
           owner.radioRequests, owner.radioWithContext, !owner.radioRequests && empty, missing);
    // A client-side nil-context rejection is an explicit boundary, not a
    // successful native read. Never manufacture a context to bypass it.
    return empty && !owner.unsupported && (!owner.radioRequests || missing);
  }
}

static struct objc_method_description method(Protocol *protocol, SEL selector) {
  struct objc_method_description d = protocol_getMethodDescription(protocol, selector, YES, YES);
  if (!d.types) d = protocol_getMethodDescription(protocol, selector, NO, YES);
  if (d.types) return d;
  unsigned count = 0;
  Protocol *__unsafe_unretained *parents = protocol_copyProtocolList(protocol, &count);
  for (unsigned i = 0; i < count && !d.types; ++i) d = method(parents[i], selector);
  free(parents);
  return d;
}

static BOOL reply_method(Protocol *protocol, const char *name, NSUInteger count) {
  struct objc_method_description d = method(protocol, sel_registerName(name));
  NSMethodSignature *sig = d.types ? [NSMethodSignature signatureWithObjCTypes:d.types] : nil;
  BOOL valid = sig && sig.numberOfArguments == count && !strcmp(sig.methodReturnType, "v") &&
               !strcmp([sig getArgumentTypeAtIndex:count - 1], "@?");
  Method handler = class_getInstanceMethod(CTMissingContext.class, sel_registerName(name));
  NSMethodSignature *implementation = handler ?
      [NSMethodSignature signatureWithObjCTypes:method_getTypeEncoding(handler)] : nil;
  valid &= implementation.numberOfArguments == count;
  // Argument count alone missed the integer descriptor-domain argument.
  // Fail before crossing NSXPC if any selected handler disagrees with its ABI.
  for (NSUInteger i = 0; valid && i < count; ++i)
    valid &= !strcmp([sig getArgumentTypeAtIndex:i], [implementation getArgumentTypeAtIndex:i]);
  printf("ctnative selector=%s encoding=%s\n", name, d.types ? d.types : "absent");
  printf("ctnative selector=%s block_reply=%d\n", name, valid);
  return valid;
}

static void data_methods(Protocol *protocol) {
  for (int required = 0; required != 2; ++required) {
    unsigned count = 0;
    struct objc_method_description *methods = protocol_copyMethodDescriptionList(protocol, required, YES, &count);
    for (unsigned i = 0; i < count; ++i) {
      const char *name = sel_getName(methods[i].name);
      if (strstr(name, "Internet") || strstr(name, "RadioAccess") || strstr(name, "DataStatus"))
        printf("ctnative data_selector=%s encoding=%s\n", name, methods[i].types);
    }
    free(methods);
  }
  unsigned count = 0;
  Protocol *__unsafe_unretained *parents = protocol_copyProtocolList(protocol, &count);
  for (unsigned i = 0; i < count; ++i) data_methods(parents[i]);
  free(parents);
}

int main(int argc, char **argv) {
  const char *mode = argc == 1 ? "info" : argc == 2 ? argv[1] : "";
  if (strcmp(mode, "info") && strcmp(mode, "data") && strcmp(mode, "radio")) return 64;
  if (ct_begin()) return 70;
  @autoreleasepool {
    printf("ctnative mode=%s\n", mode);
    // Force the linked framework to load without instantiating a network reader.
    if (![CTTelephonyNetworkInfo class]) return 71;
    Protocol *protocol = NSProtocolFromString(@"CTXPCServiceInterface");
    if (!protocol) {
      puts("ctnative service_protocol=absent");
#if TARGET_OS_IPHONE
      return 72;
#else
      puts("done");
      return 0;
#endif
    }
    data_methods(protocol);
    BOOL valid = reply_method(protocol, "getDescriptorsForDomain:completion:", 4);
    valid &= reply_method(protocol, "getCurrentDataSubscriptionContext:", 3);
    valid &= reply_method(protocol, "getActiveContexts:", 3);
    valid &= reply_method(protocol, "registerForNotifications:completion:", 4);
    valid &= reply_method(protocol, "getDataStatus:completion:", 4);
    valid &= reply_method(protocol, "sendRequest:completionHandler:", 4);
    if (!valid) return 73;
    if (!strcmp(mode, "radio") &&
        !method(protocol, @selector(copyRadioAccessTechnology:completion:)).types) {
      puts("ctnative radio_service_selector=absent native_read=unproven");
      puts("ctnative skip=legacy_radio_selector_absent");
      return 77;
    }
    if (!strcmp(mode, "radio"))
      valid &= reply_method(protocol, "copyRadioAccessTechnology:completion:", 4);
    Class client = NSClassFromString(@"CoreTelephonyClient");
    for (NSString *name in @[@"initWithQueue:", @"initWithQueue:connection:", @"setConnection:",
                             @"getCurrentDataSubscriptionContext:", @"registerForNotifications:"])
      printf("ctnative client_selector=%s present=%d\n", name.UTF8String,
             [client instancesRespondToSelector:NSSelectorFromString(name)]);
    Class context = NSClassFromString(@"CTXPCServiceSubscriptionContext");
    for (NSString *name in @[@"init", @"initWithSlot:", @"initWithUUID:andSlot:",
                             @"slotID", @"uuid", @"accountID"])
      printf("ctnative context_selector=%s present=%d\n", name.UTF8String,
             [context instancesRespondToSelector:NSSelectorFromString(name)]);
    Class descriptor = NSClassFromString(@"CTServiceDescriptor");
    for (NSString *name in @[@"telephonyDescriptorWithInstance:", @"defaultServiceDescriptor"])
      printf("ctnative descriptor_factory=%s present=%d\n", name.UTF8String,
             [descriptor respondsToSelector:NSSelectorFromString(name)]);
    Class container = NSClassFromString(@"CTServiceDescriptorContainer");
    for (NSString *name in @[@"initWithDescriptors:", @"descriptors"]) {
      Method entry = class_getInstanceMethod(container, NSSelectorFromString(name));
      printf("ctnative descriptor_container_selector=%s encoding=%s\n", name.UTF8String,
             entry ? method_getTypeEncoding(entry) : "absent");
    }
    // The current source has no native subscription identifier, slot or account.
    // Constructor presence alone does not supply a valid mapping for a live line.
    puts("ctnative source_mapping=missing_slot_and_context ui_acceptance=unproven");
    if (!valid) return 73;
    if (!native_context_boundary(protocol, mode)) return 74;
    puts("done");
    return 0;
  }
}
