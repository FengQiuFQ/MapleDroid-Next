// SPDX-License-Identifier: GPL-3.0-or-later
// Real CoreTelephony models, client and anonymous NSXPC, with the production
// publisher. Test inputs are local enums/lifetimes, never device subscriptions.
#import "../../guest/cellular/native_service.m"
#include "ctprobe.h"
#define main ctpublish_disabled_native_main
#include "../../guest/cellular/native_main.m"
#undef main
// A stale job must exit before requesting a real source subscription.
void idroid_follow_lines(void) { abort(); }

@interface CTNativeTestListener : NSObject
+ (id)anonymousListener;
@property(weak) id delegate;
@property(readonly) id endpoint;
- (void)resume;
- (void)invalidate;
@end
@interface CTNativeTestConnection : IDCTConnection
- (id)initWithListenerEndpoint:(id)endpoint;
@end
@interface CTNativeTestClient : NSObject
- (id)initWithQueue:(dispatch_queue_t)queue;
- (void)getDescriptorsForDomain:(NSInteger)domain completion:(void (^)(id, NSError *))reply;
- (void)getCurrentDataSubscriptionContext:(void (^)(id, NSError *))reply;
- (void)getCurrentDataServiceDescriptor:(void (^)(id, NSError *))reply;
- (void)copyRadioAccessTechnology:(id)context completion:(void (^)(id, NSError *))reply;
- (BOOL)supportsCellular;
@end
@interface CTNativeTestProxy : NSObject
- (void)getDescriptorsForDomain:(NSInteger)domain completion:(void (^)(id, NSError *))reply;
- (void)getCurrentDataSubscriptionContext:(void (^)(id, NSError *))reply;
- (void)getCurrentDataServiceDescriptor:(void (^)(id, NSError *))reply;
- (void)getDataStatus:(id)context completion:(void (^)(id, NSError *))reply;
- (void)registerForNotifications:(NSArray *)events completion:(void (^)(NSError *))reply;
- (void)getSubscriptionInfo:(void (^)(id, NSError *))reply;
- (void)getStewieSupport:(void (^)(id, NSError *))reply;
@end

static unsigned checks;
#define CHECK(c) do { ++checks; if (!(c)) { printf("ctpublish failed: %s\n", #c); return NO; } } while (0)
static BOOL wait_for(dispatch_semaphore_t signal) {
  return !dispatch_semaphore_wait(signal, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC));
}

@interface CTNativeTestDelegate : NSObject
@property(strong) dispatch_semaphore_t signal;
@property unsigned changes;
@property(strong) dispatch_semaphore_t currentSignal;
@property(strong) NSMutableArray *currentDescriptors;
@end
@implementation CTNativeTestDelegate
- (id)init {
  if ((self = [super init])) {
    _signal = dispatch_semaphore_create(0);
    _currentSignal = dispatch_semaphore_create(0);
    _currentDescriptors = [NSMutableArray new];
  }
  return self;
}
- (void)subscriptionInfoDidChange {
  @synchronized(self) { ++_changes; }
  dispatch_semaphore_signal(_signal);
}
- (void)activeSubscriptionsDidChange {}
- (void)currentDataServiceDescriptorChanged:(id)descriptor {
  @synchronized(self) { [_currentDescriptors addObject:descriptor ?: [NSNull null]]; }
  dispatch_semaphore_signal(_currentSignal);
}
@end

// Selected request metadata only, never descriptions, identifiers or payloads.
@interface CTNativeTestService : IDroidCTService
@property unsigned contextReads;
@property unsigned descriptorReads;
@property unsigned envelopeReads;
@end
@implementation CTNativeTestService
- (void)getCurrentDataSubscriptionContext:(void (^)(id, NSError *))reply {
  @synchronized(self) { ++_contextReads; }
  puts("ctpublish handler=getCurrentDataSubscriptionContext:");
  [super getCurrentDataSubscriptionContext:reply];
}
- (void)getCurrentDataServiceDescriptor:(void (^)(id, NSError *))reply {
  @synchronized(self) { ++_descriptorReads; }
  puts("ctpublish handler=getCurrentDataServiceDescriptor:");
  [super getCurrentDataServiceDescriptor:reply];
}
- (void)sendRequest:(id)request completionHandler:(void (^)(id, NSError *))reply {
  @synchronized(self) { ++_envelopeReads; }
  printf("ctpublish request_class=%s\n", class_getName([request class]));
  [super sendRequest:request completionHandler:reply];
}
- (void)doesNotRecognizeSelector:(SEL)selector {
  printf("ctpublish unsupported_selector=%s\n", sel_getName(selector));
  [super doesNotRecognizeSelector:selector];
}
@end

static id endpoint;
static IMP originalConnect, originalSimple;
typedef id (*CTNativeInit)(id, SEL, id, NSUInteger) __attribute__((ns_returns_retained));
static id native_connect(id self, SEL sel, NSString *name, NSUInteger options) __attribute__((ns_returns_retained));
static id native_connect(id self, SEL sel, NSString *name, NSUInteger options) {
  if ([name isEqualToString:@"com.apple.commcenter.coretelephony.xpc"])
    return [(CTNativeTestConnection *)self initWithListenerEndpoint:endpoint];
  return ((CTNativeInit)originalConnect)(self, sel, name, options);
}
typedef id (*CTNativeSimpleInit)(id, SEL, id) __attribute__((ns_returns_retained));
static id native_simple(id self, SEL sel, NSString *name) __attribute__((ns_returns_retained));
static id native_simple(id self, SEL sel, NSString *name) {
  if ([name isEqualToString:@"com.apple.commcenter.coretelephony.xpc"])
    return [(CTNativeTestConnection *)self initWithListenerEndpoint:endpoint];
  return ((CTNativeSimpleInit)originalSimple)(self, sel, name);
}

static id read_value(id peer, unsigned kind, id context, NSInteger *code) {
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  __block id value;
  __block NSError *failure;
  void (^reply)(id, NSError *) = ^(id result, NSError *error) {
    value = result; failure = error; dispatch_semaphore_signal(done);
  };
  switch (kind) {
    case 0: [peer getDescriptorsForDomain:1 completion:reply]; break;
    case 1: [peer getCurrentDataSubscriptionContext:reply]; break;
    case 2: [peer getCurrentDataServiceDescriptor:reply]; break;
    case 3: [peer getDataStatus:context completion:reply]; break;
    case 4: [peer copyRadioAccessTechnology:context completion:reply]; break;
    case 5: [peer getSubscriptionInfo:reply]; break;
    case 6: [peer getStewieSupport:reply]; break;
  }
  if (!wait_for(done)) { *code = ETIMEDOUT; return nil; }
  *code = failure ? ([failure.domain isEqual:NSPOSIXErrorDomain] ? failure.code : EIO) : 0;
  printf("ctpublish read_kind=%u present=%d error_code=%ld\n", kind, value != nil, (long)*code);
  return value;
}

static struct IDroidSubscription source(uint64_t session, uint32_t generation) {
  uint64_t now = idroid_line_now();
  return (struct IDroidSubscription){
    .watch = {.current = {generation, IDROID_PS_REGISTERED, IDROID_RAT_LTE}, .started = 1},
    .opened = now, .sampled = now, .expires = now + 2 * NSEC_PER_SEC,
    .session = session, .active_since = now, .lease_since = now,
  };
}

static BOOL delayed_renewal(CTNativeTestService *owner, id proxy) {
  struct IDroidSubscription initial = source(10, 40);
  initial.expires = initial.sampled + 200 * NSEC_PER_MSEC;
  [owner updateSource:&initial];
  NSInteger code = 0;
  id original = read_value(proxy, 1, nil, &code);
  CHECK(original && !code);
  struct IDroidSubscription timely = initial;
  timely.sampled = idroid_line_now();
  timely.expires = timely.sampled + 2 * NSEC_PER_SEC;
  CHECK(timely.sampled < initial.expires);
  usleep(250000); // the transport accepted a renewal before the owner's queue ran
  [owner updateSource:&timely];
  CHECK([read_value(proxy, 1, nil, &code) isEqual:original] && !code);
  // If a timer/read already withdrew, accept a newer live sample under a new
  // native identity; the old context must stay retired.
  timely.sampled = idroid_line_now();
  timely.expires = timely.sampled + 200 * NSEC_PER_MSEC;
  [owner updateSource:&timely];
  struct IDroidSubscription queued = timely;
  queued.sampled = idroid_line_now();
  queued.expires = queued.sampled + 2 * NSEC_PER_SEC;
  usleep(250000);
  [owner expire];
  CHECK(!read_value(proxy, 1, nil, &code) && code == ENODATA);
  [owner updateSource:&queued];
  id replacement = read_value(proxy, 1, nil, &code);
  CHECK(replacement && !code && ![replacement isEqual:original]);
  CHECK(!read_value(proxy, 3, original, &code) && code == ESTALE);
  return YES;
}

static BOOL unregistered_gap(CTNativeTestService *owner, id proxy) {
  struct IDroidSubscription line = {.opened = idroid_line_now(), .session = 11};
  struct IDroidCellularSample sample = {{41, IDROID_PS_UNREGISTERED, IDROID_RAT_UNKNOWN}, 200 * NSEC_PER_MSEC};
  struct IDroidCellularLine events[2];
  uint64_t now = idroid_line_now();
  CHECK(idroid_receive_line(&line, &sample, sizeof sample, now, now, events) == 1);
  [owner updateSource:&line];
  NSInteger code = 0;
  id original = read_value(proxy, 1, nil, &code);
  CHECK(original && !code && !line.active_since);
  usleep(250000);
  now = idroid_line_now();
  sample.remaining_ns = 2 * NSEC_PER_SEC;
  CHECK(idroid_receive_line(&line, &sample, sizeof sample, now, now, events) == 2);
  struct IDroidSubscription withdrawn = line;
  idroid_revoke_line(&withdrawn);
  [owner updateSource:&withdrawn];
  [owner updateSource:&line];
  id replacement = read_value(proxy, 1, nil, &code);
  CHECK(replacement && !code && ![replacement isEqual:original] && !line.active_since);
  CHECK(!read_value(proxy, 3, original, &code) && code == ESTALE);
  return YES;
}

// Actual native NSXPC callback delivery, not a local reader or a substitute
// consumer. The old production code emits none of these typed snapshots.
static BOOL current_values(CTNativeTestDelegate *delegate, NSArray *expected) {
  NSUInteger count = 0;
  do {
    @synchronized(delegate) { count = delegate.currentDescriptors.count; }
    if (count >= expected.count) break;
    CHECK(wait_for(delegate.currentSignal));
  } while (YES);
  @synchronized(delegate) { CHECK([delegate.currentDescriptors isEqual:expected]); }
  return YES;
}

static BOOL current_data_notifications(void) {
  struct objc_method_description d = ct_method(
      NSProtocolFromString(@"CoreTelephonyClientDelegateProxyInterface"),
      NSSelectorFromString(@"currentDataServiceDescriptorChanged:"));
  NSMethodSignature *abi = d.types ? [NSMethodSignature signatureWithObjCTypes:d.types] : nil;
  CHECK(abi.numberOfArguments == 3 && !strcmp(abi.methodReturnType, "v") &&
        !strcmp([abi getArgumentTypeAtIndex:2], "@"));
  CTNativeTestService *owner = [CTNativeTestService new];
  struct IDroidSubscription first = source(50, 70);
  first.expires += 5 * NSEC_PER_SEC;
  [owner updateSource:&first];
  CTNativeTestListener *listener = [(id)NSClassFromString(@"NSXPCListener") anonymousListener];
  listener.delegate = owner;
  [listener resume];
  NSMutableArray *peers = [NSMutableArray new], *observers = [NSMutableArray new];
  id oldDescriptor;
  NSInteger code = 0;
  // Two late subscribers each receive one existing snapshot. Registering a
  // second peer must not replay another snapshot to the first peer.
  for (unsigned i = 0; i < 2; ++i) {
    CTNativeTestConnection *peer = [(id)[NSClassFromString(@"NSXPCConnection") alloc]
        initWithListenerEndpoint:listener.endpoint];
    peer.remoteObjectInterface = [(id)NSClassFromString(@"NSXPCInterface")
        interfaceWithProtocol:NSProtocolFromString(@"CTXPCServiceInterface")];
    peer.exportedInterface = [(id)NSClassFromString(@"NSXPCInterface")
        interfaceWithProtocol:NSProtocolFromString(@"CoreTelephonyClientDelegateProxyInterface")];
    CTNativeTestDelegate *delegate = [CTNativeTestDelegate new];
    peer.exportedObject = delegate;
    [peer resume];
    [peers addObject:peer];
    [observers addObject:delegate];
    CTNativeTestProxy *proxy = [peer remoteObjectProxyWithErrorHandler:^(NSError *error) {
      printf("ctpublish current_callback_transport_error=%ld\n", (long)error.code);
    }];
    id descriptor = read_value(proxy, 2, nil, &code);
    CHECK(descriptor && !code);
    if (!i) oldDescriptor = descriptor;
    else CHECK([descriptor isEqual:oldDescriptor]);
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block BOOL registered = NO;
    [proxy registerForNotifications:@[@"currentDataServiceDescriptorChanged:"] completion:^(NSError *error) {
      registered = !error; dispatch_semaphore_signal(done);
    }];
    CHECK(wait_for(done) && registered);
    CHECK(current_values(delegate, @[oldDescriptor]));
  }
  CTNativeTestProxy *proxy = [peers[0] remoteObjectProxyWithErrorHandler:^(NSError *error) { (void)error; }];
  // A heartbeat is silent. A changed source must deliver loss before its new
  // descriptor, on each real peer's ordered callback stream.
  first.sampled = idroid_line_now();
  [owner updateSource:&first];
  struct IDroidSubscription second = source(50, 71);
  [owner updateSource:&second];
  id newDescriptor = read_value(proxy, 2, nil, &code);
  CHECK(newDescriptor && !code && ![newDescriptor isEqual:oldDescriptor]);
  id nilValue = [NSNull null];
  for (CTNativeTestDelegate *delegate in observers)
    CHECK(current_values(delegate, @[oldDescriptor, nilValue, newDescriptor]));
  [owner updateSource:NULL];
  [owner updateSource:&second]; // closed-session replay cannot re-publish
  struct IDroidSubscription restored = source(51, 71);
  [owner updateSource:&restored];
  id restoredDescriptor = read_value(proxy, 2, nil, &code);
  CHECK(restoredDescriptor && !code && ![restoredDescriptor isEqual:newDescriptor]);
  for (CTNativeTestDelegate *delegate in observers)
    CHECK(current_values(delegate, @[oldDescriptor, nilValue, newDescriptor, nilValue, restoredDescriptor]));
  // With no timer/read having run, registration must retire an expired lease,
  // notify existing peers once and seed only nil to the new subscriber.
  restored.sampled = idroid_line_now();
  restored.expires = restored.sampled + 10 * NSEC_PER_MSEC;
  [owner updateSource:&restored];
  usleep(20000);
  CTNativeTestConnection *late = [(id)[NSClassFromString(@"NSXPCConnection") alloc]
      initWithListenerEndpoint:listener.endpoint];
  late.remoteObjectInterface = [peers[0] remoteObjectInterface];
  late.exportedInterface = [peers[0] exportedInterface];
  CTNativeTestDelegate *lateDelegate = [CTNativeTestDelegate new];
  late.exportedObject = lateDelegate;
  [late resume];
  CTNativeTestProxy *lateProxy = [late remoteObjectProxyWithErrorHandler:^(NSError *error) { (void)error; }];
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  __block BOOL registered = NO;
  [lateProxy registerForNotifications:@[@"currentDataServiceDescriptorChanged:"] completion:^(NSError *error) {
    registered = !error; dispatch_semaphore_signal(done);
  }];
  CHECK(wait_for(done) && registered && current_values(lateDelegate, @[nilValue]));
  for (CTNativeTestDelegate *delegate in observers)
    CHECK(current_values(delegate, @[oldDescriptor, nilValue, newDescriptor, nilValue, restoredDescriptor, nilValue]));
  CHECK(!read_value(lateProxy, 2, nil, &code) && code == ENODATA);
  [late invalidate];
  for (CTNativeTestConnection *peer in peers) [peer invalidate];
  [listener invalidate];
  puts("ctpublish current_data_notifications=accepted device_ui=unverified");
  return YES;
}

static BOOL exercise(void) {
  CHECK(!idroid_ct_enabled(IDROID_CT_NATIVE_ENABLED));
  CHECK(ctpublish_disabled_native_main(1, NULL) == 0);
  [CTTelephonyNetworkInfo class];
  Protocol *protocol = NSProtocolFromString(@"CTXPCServiceInterface");
  for (NSString *name in @[@"getDescriptorsForDomain:completion:", @"getCurrentDataSubscriptionContext:",
                           @"getCurrentDataServiceDescriptor:", @"registerForNotifications:completion:"]) {
    struct objc_method_description d = ct_method(protocol, NSSelectorFromString(name));
    printf("ctpublish selector=%s encoding=%s\n", name.UTF8String, d.types ? d.types : "absent");
  }
  CHECK([IDroidCTService available]);
  CTNativeTestService *owner = [CTNativeTestService new];
  CTNativeTestListener *listener = [(id)NSClassFromString(@"NSXPCListener") anonymousListener];
  listener.delegate = owner;
  [listener resume];
  endpoint = listener.endpoint;
  CHECK(endpoint != nil);
  CTNativeTestConnection *connection = [(id)[NSClassFromString(@"NSXPCConnection") alloc] initWithListenerEndpoint:endpoint];
  connection.remoteObjectInterface = [(id)NSClassFromString(@"NSXPCInterface") interfaceWithProtocol:NSProtocolFromString(@"CTXPCServiceInterface")];
  connection.exportedInterface = [(id)NSClassFromString(@"NSXPCInterface") interfaceWithProtocol:NSProtocolFromString(@"CoreTelephonyClientDelegateProxyInterface")];
  CTNativeTestDelegate *delegate = [CTNativeTestDelegate new];
  connection.exportedObject = delegate;
  [connection resume];
  CTNativeTestProxy *proxy = [connection remoteObjectProxyWithErrorHandler:^(NSError *error) {
    printf("ctpublish transport_error=%ld\n", (long)error.code);
  }];
  dispatch_semaphore_t registered = dispatch_semaphore_create(0);
  __block BOOL subscribed = NO;
  [proxy registerForNotifications:@[@"subscriptionInfoDidChange", @"activeSubscriptionsDidChange"] completion:^(NSError *error) {
    subscribed = error == nil; dispatch_semaphore_signal(registered);
  }];
  CHECK(wait_for(registered) && subscribed);
  NSInteger code = 0;
  CHECK(!read_value(proxy, 0, nil, &code) && code == ENODATA);

  struct IDroidSubscription first = source(1, 11);
  first.expires += 5 * NSEC_PER_SEC; // allow actual asynchronous consumer bootstrap
  [owner updateSource:&first];
  CHECK(wait_for(delegate.signal));
  IDCTModel *container = read_value(proxy, 0, nil, &code);
  CHECK(!code && container.descriptors.count == 1);
  IDCTModel *oldDescriptor = container.descriptors.firstObject;
  IDCTModel *oldContext = read_value(proxy, 1, nil, &code);
  CHECK(!code && oldContext.uuid != nil);
  CHECK([[(id)NSClassFromString(@"CTServiceDescriptor") descriptorWithSubscriptionContext:oldContext] isEqual:oldDescriptor]);
  CHECK([read_value(proxy, 2, nil, &code) isEqual:oldDescriptor] && !code);
  CHECK(!read_value(proxy, 3, oldContext, &code) && code == ENODATA);
  puts("ctpublish native_model_and_nsxpc=accepted");
  // Replay the exact selectors from the unified b97f047d device abort.
  // Their actual NSXPC ABI must match before the process is exposed to calls.
  for (NSString *name in @[@"getSubscriptionInfo:", @"getStewieSupport:"]) {
    struct objc_method_description d = ct_method(protocol, NSSelectorFromString(name));
    NSMethodSignature *abi = d.types ? [NSMethodSignature signatureWithObjCTypes:d.types] : nil;
    CHECK(abi && abi.numberOfArguments == 3 && !strcmp(abi.methodReturnType, "v") &&
          !strcmp([abi getArgumentTypeAtIndex:2], "@?"));
  }
  id subscriptionInfo = read_value(proxy, 5, nil, &code);
  CHECK(subscriptionInfo && !code &&
        [subscriptionInfo isKindOfClass:NSClassFromString(@"CTXPCServiceSubscriptionInfo")]);
  NSArray *subscriptions = [subscriptionInfo valueForKey:@"subscriptions"];
  CHECK(subscriptions.count == 1 && [subscriptions.firstObject isEqual:oldContext]);
  NSArray *valid = [subscriptionInfo valueForKey:@"subscriptionsValid"];
  NSArray *inUse = [subscriptionInfo valueForKey:@"subscriptionsInUse"];
  printf("ctpublish subscription_classifications valid=%lu in_use=%lu\n",
         (unsigned long)valid.count, (unsigned long)inUse.count);
  CHECK(!valid.count && !inUse.count);
  CHECK(!read_value(proxy, 6, nil, &code) && code == ENOTSUP);
  puts("ctpublish device_abort_selectors=accepted");

  // An actual CoreTelephonyClient consumes the production container/context.
  Class cls = NSClassFromString(@"NSXPCConnection");
  Method method = class_getInstanceMethod(cls, @selector(initWithMachServiceName:options:));
  originalConnect = method_setImplementation(method, (IMP)native_connect);
  Method simple = class_getInstanceMethod(cls, @selector(initWithMachServiceName:));
  if (simple) originalSimple = method_setImplementation(simple, (IMP)native_simple);
  CTNativeTestClient *client = [(id)[NSClassFromString(@"CoreTelephonyClient") alloc]
      initWithQueue:dispatch_queue_create("dev.idroid.tests.native-client", NULL)];
  IDCTModel *nativeContainer = read_value(client, 0, nil, &code);
  CHECK(!code && [nativeContainer.descriptors isEqual:container.descriptors]);
  // A native client may cache current-data selection separately from the
  // descriptor list. Require the real consumer to accept the typed snapshot;
  // do not force supportsCellular, replace the consumer or invent a device.
  printf("ctpublish consumer_supports_cellular=%d\n", [client supportsCellular]);
  NSDate *currentDeadline = [NSDate dateWithTimeIntervalSinceNow:1.0];
  id selected;
  do {
    selected = read_value(client, 2, nil, &code);
    if (selected || code != ENODEV) break;
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
  } while (currentDeadline.timeIntervalSinceNow > 0);
  CHECK(selected && !code && [selected isEqual:oldDescriptor]);
  CHECK([read_value(client, 1, nil, &code) isEqual:oldContext] && !code);
  puts("ctpublish actual_descriptor_client=accepted unscoped_context=accepted");
  CHECK([read_value(client, 4, oldContext, &code) isEqual:CTRadioAccessTechnologyLTE] && !code);
  puts("ctpublish actual_context_scoped_radio=accepted");
  // Exercise the native current-data descriptor and public info consumer,
  // not just a manually context-scoped request. Never print routing keys.
  NSInteger currentCode = 0;
  id currentDescriptor = read_value(client, 2, nil, &currentCode);
  printf("ctpublish current_descriptor_present=%d current_descriptor_error=%ld\n",
         currentDescriptor != nil, (long)currentCode);
  for (NSString *name in @[@"supportsCellular", @"getCurrentDataServiceDescriptor:",
                           @"getCurrentDataSubscriptionContext:"]) {
    Method getter = class_getInstanceMethod([client class], NSSelectorFromString(name));
    printf("ctpublish consumer_selector=%s encoding=%s\n", name.UTF8String,
           getter ? method_getTypeEncoding(getter) : "absent");
  }
  CTTelephonyNetworkInfo *info = [CTTelephonyNetworkInfo new];
  NSDate *infoDeadline = [NSDate dateWithTimeIntervalSinceNow:1.0];
  BOOL infoRead = NO;
  while (infoDeadline.timeIntervalSinceNow > 0) {
    NSString *key = info.dataServiceIdentifier;
    NSDictionary *rats = info.serviceCurrentRadioAccessTechnology;
    infoRead = key.length && [rats[key] isEqual:CTRadioAccessTechnologyLTE];
    if (infoRead) break;
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
  }
  @synchronized(owner) {
    printf("ctpublish native_info_accepted=%d descriptors=%u contexts=%u envelopes=%u\n",
           infoRead, owner.descriptorReads, owner.contextReads, owner.envelopeReads);
  }
  CHECK(currentDescriptor && !currentCode && [currentDescriptor isEqual:oldDescriptor]);
  CHECK(infoRead);
  puts("ctpublish unscoped_consumer=accepted device_ui=unverified");

  struct IDroidSubscription heartbeat = first;
  heartbeat.sampled = idroid_line_now();
  heartbeat.expires = heartbeat.sampled + 2 * NSEC_PER_SEC;
  [owner updateSource:&heartbeat];
  CHECK([read_value(proxy, 1, nil, &code) isEqual:oldContext] && !code);
  // A real state change within one lease keeps its routing identity while
  // invalidating the native consumer's cached view. Heartbeats stay silent.
  while (!dispatch_semaphore_wait(delegate.signal, DISPATCH_TIME_NOW)) {}
  heartbeat.sampled = idroid_line_now();
  heartbeat.watch.current.technology = IDROID_RAT_NR;
  [owner updateSource:&heartbeat];
  CHECK(wait_for(delegate.signal));
  CHECK([read_value(proxy, 1, nil, &code) isEqual:oldContext] && !code);
  CHECK([read_value(client, 4, oldContext, &code) isEqual:CTRadioAccessTechnologyNR] && !code);
  heartbeat.sampled = idroid_line_now();
  heartbeat.watch.current.registration = IDROID_PS_UNREGISTERED;
  heartbeat.watch.current.technology = IDROID_RAT_UNKNOWN;
  heartbeat.active_since = 0;
  [owner updateSource:&heartbeat];
  CHECK(wait_for(delegate.signal));
  CHECK([read_value(proxy, 1, nil, &code) isEqual:oldContext] && !code);
  CHECK(!read_value(client, 4, oldContext, &code) && code == ENODATA);
  puts("ctpublish same_lease_state_notifications=accepted");
  struct IDroidSubscription replacement = source(1, 12);
  struct IDroidSubscription withdrawn = replacement;
  idroid_revoke_line(&withdrawn);
  [owner updateSource:&withdrawn];
  CHECK(wait_for(delegate.signal));
  CHECK(!read_value(proxy, 0, nil, &code) && code == ENODATA);
  [owner updateSource:&heartbeat];
  CHECK(!read_value(proxy, 0, nil, &code) && code == ENODATA);
  [owner updateSource:&replacement];
  CHECK(wait_for(delegate.signal));
  IDCTModel *newContext = read_value(proxy, 1, nil, &code);
  CHECK(!code && newContext && ![newContext isEqual:oldContext]);
  CHECK(!read_value(proxy, 3, oldContext, &code) && code == ESTALE);
  CHECK(!read_value(client, 4, oldContext, &code) && code == ESTALE);
  CHECK([read_value(client, 4, newContext, &code) isEqual:CTRadioAccessTechnologyLTE] && !code);
  CHECK(!read_value(proxy, 3, newContext, &code) && code == ENODATA);
  // Replaying the revoked positive half of the very same sample is rejected.
  struct IDroidSubscription revoked = replacement;
  idroid_revoke_line(&revoked);
  revoked.sampled = idroid_line_now();
  [owner updateSource:&revoked];
  CHECK(wait_for(delegate.signal));
  replacement.sampled = revoked.sampled;
  [owner updateSource:&replacement];
  CHECK(!read_value(proxy, 0, nil, &code) && code == ENODATA);

  struct IDroidSubscription noService = source(1, 13);
  noService.watch.current.registration = IDROID_PS_UNREGISTERED;
  noService.watch.current.technology = IDROID_RAT_UNKNOWN;
  noService.active_since = 0;
  [owner updateSource:&noService];
  CHECK(wait_for(delegate.signal));
  CHECK(read_value(proxy, 1, nil, &code) && !code);
  id noServiceContext = read_value(proxy, 1, nil, &code);
  CHECK(!read_value(client, 4, noServiceContext, &code) && code == ENODATA);
  // Neither PS-unregistered nor an unknown RAT proves CT data attachment.
  CHECK(!read_value(proxy, 3, read_value(proxy, 1, nil, &code), &code) && code == ENODATA);
  [owner updateSource:NULL];
  CHECK(wait_for(delegate.signal));
  [owner updateSource:&noService];
  CHECK(!read_value(proxy, 1, nil, &code) && code == ENODATA);
  struct IDroidSubscription restored = source(2, 13);
  [owner updateSource:&restored];
  CHECK(wait_for(delegate.signal));
  CHECK(read_value(proxy, 1, nil, &code) && !code);
  CHECK(!read_value(proxy, 3, newContext, &code) && code == ESTALE);
  restored.sampled = idroid_line_now();
  restored.expires = restored.sampled + 10 * NSEC_PER_MSEC;
  [owner updateSource:&restored];
  usleep(20000);
  [owner expire];
  CHECK(wait_for(delegate.signal));
  CHECK(!read_value(proxy, 1, nil, &code) && code == ENODATA);
  CHECK(!read_value(proxy, 5, nil, &code) && code == ENODATA);
  CHECK(!read_value(proxy, 6, nil, &code) && code == ENOTSUP);
  puts("ctpublish replacement_loss_expiry_replay=accepted");
  BOOL renewal = delayed_renewal(owner, proxy);
  BOOL unregistered = unregistered_gap(owner, proxy);
  printf("ctpublish delayed_renewal=%d unregistered_gap=%d\n", renewal, unregistered);
  CHECK(renewal && unregistered);
  method_setImplementation(method, originalConnect);
  if (simple) method_setImplementation(simple, originalSimple);
  [connection invalidate];
  [listener invalidate];
  return YES;
}

int main(int argc, char **argv) {
  if (ct_begin()) return 70;
  alarm(15);
  BOOL callbacksOnly = argc == 2 && !strcmp(argv[1], "current-data-notifications");
  if (argc != 1 && !callbacksOnly) return 64;
  @autoreleasepool {
    if (![IDroidCTService available]) return 69;
    if ((!callbacksOnly && !exercise()) || !current_data_notifications()) return 1;
    printf("ctpublish checks=%u device_ui=unverified\n", checks);
    puts("done");
  }
  return 0;
}
