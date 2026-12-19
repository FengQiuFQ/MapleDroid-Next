// SPDX-License-Identifier: GPL-3.0-or-later
// Interface declarations: tiann/iDroid #2419 (30eb288d), and
// DevelopCubeLab/CellularInfo (9a8cf71b), Head/CTServiceDescriptor.h,
// CTServiceDescriptorContainer.h, CTXPCServiceSubscriptionContext.h and
// CTXPCServiceSubscriptionInfo.h.
// Implemented independently. No modem, SIM properties or SystemStatus setters.
#import "native_service.h"
#import <CoreTelephony/CTTelephonyNetworkInfo.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <errno.h>

// The iOS SDK hides NSXPC declarations; use the runtime's actual classes.
@interface IDCTInterface : NSObject
+ (id)interfaceWithProtocol:(Protocol *)protocol;
@end
@interface IDCTConnection : NSObject
@property(strong) id exportedInterface;
@property(strong) id exportedObject;
@property(strong) id remoteObjectInterface;
@property(copy) void (^invalidationHandler)(void);
@property(copy) void (^interruptionHandler)(void);
+ (id)currentConnection;
- (id)remoteObjectProxyWithErrorHandler:(void (^)(NSError *))handler;
- (void)resume;
- (void)invalidate;
@end
@interface IDCTModel : NSObject
+ (id)telephonyDescriptorWithInstance:(NSNumber *)instance;
+ (id)contextWithServiceDescriptor:(id)descriptor;
+ (id)descriptorWithSubscriptionContext:(id)context;
- (id)initWithDescriptors:(NSArray *)descriptors;
@property(readonly) NSArray *descriptors;
@property(readonly) NSNumber *instance;
@property(readonly) NSInteger domain;
@property(readonly) NSInteger slotID;
@property(readonly) NSUUID *uuid;
@property(strong) NSArray *subscriptions;
@end

static struct objc_method_description ct_method(Protocol *protocol, SEL selector) {
  struct objc_method_description d = protocol_getMethodDescription(protocol, selector, YES, YES);
  if (!d.types) d = protocol_getMethodDescription(protocol, selector, NO, YES);
  if (d.types) return d;
  unsigned count = 0;
  Protocol *__unsafe_unretained *parents = protocol_copyProtocolList(protocol, &count);
  for (unsigned i = 0; i < count && !d.types; ++i) d = ct_method(parents[i], selector);
  free(parents);
  return d;
}

static NSError *ct_error(int code) {
  return [NSError errorWithDomain:NSPOSIXErrorDomain code:code userInfo:nil];
}

@interface IDroidCTService () {
  dispatch_queue_t _queue;
  struct IDroidSubscription _source;
  uint64_t _lastSession, _lastSample, _closedSession;
  NSInteger _nextInstance;
  uint64_t _retiredSession, _retiredLease;
  uint32_t _retiredGeneration;
  uint64_t _retiredSample;
  IDCTModel *_descriptor, *_context;
  NSMutableSet *_peers, *_subscribers;
}
@end

@implementation IDroidCTService
+ (BOOL)available {
  // Loading the actual framework establishes the protocol and model classes.
  if (![CTTelephonyNetworkInfo class]) return NO;
  Protocol *protocol = NSProtocolFromString(@"CTXPCServiceInterface");
  Protocol *callbacks = NSProtocolFromString(@"CoreTelephonyClientDelegateProxyInterface");
  if (!protocol || !callbacks) return NO;
  for (NSString *name in @[@"getDescriptorsForDomain:completion:",
                           @"getCurrentDataSubscriptionContext:",
                           @"getCurrentDataServiceDescriptor:",
                           @"getSubscriptionInfo:", @"getStewieSupport:",
                           @"registerForNotifications:completion:",
                           @"getDataStatus:completion:", @"sendRequest:completionHandler:"]) {
    SEL sel = NSSelectorFromString(name);
    struct objc_method_description d = ct_method(protocol, sel);
    Method handler = class_getInstanceMethod(self, sel);
    NSMethodSignature *a = d.types ? [NSMethodSignature signatureWithObjCTypes:d.types] : nil;
    NSMethodSignature *b = handler ? [NSMethodSignature signatureWithObjCTypes:method_getTypeEncoding(handler)] : nil;
    if (!a || !b || a.numberOfArguments != b.numberOfArguments ||
        strcmp(a.methodReturnType, b.methodReturnType)) return NO;
    for (NSUInteger i = 0; i < a.numberOfArguments; ++i)
      if (strcmp([a getArgumentTypeAtIndex:i], [b getArgumentTypeAtIndex:i])) return NO;
  }
  for (NSString *name in @[@"subscriptionInfoDidChange", @"activeSubscriptionsDidChange"])
    if (!ct_method(callbacks, NSSelectorFromString(name)).types) return NO;
  return [NSClassFromString(@"CTServiceDescriptor") respondsToSelector:@selector(telephonyDescriptorWithInstance:)] &&
      [NSClassFromString(@"CTServiceDescriptor") respondsToSelector:@selector(descriptorWithSubscriptionContext:)] &&
      [NSClassFromString(@"CTXPCServiceSubscriptionContext") respondsToSelector:@selector(contextWithServiceDescriptor:)] &&
      [NSClassFromString(@"CTXPCServiceSubscriptionInfo") instancesRespondToSelector:@selector(setSubscriptions:)] &&
      [NSClassFromString(@"CTServiceDescriptorContainer") instancesRespondToSelector:@selector(initWithDescriptors:)];
}

- (BOOL)respondsToSelector:(SEL)selector {
  // NSXPC may check the exported object's dispatch support before invoking
  // Objective-C forwarding. Protocol-only support ends in a transport error.
  return [super respondsToSelector:selector] ||
      ct_method(NSProtocolFromString(@"CTXPCServiceInterface"), selector).types != NULL;
}

- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector {
  NSMethodSignature *signature = [super methodSignatureForSelector:selector];
  if (signature) return signature;
  struct objc_method_description d = ct_method(NSProtocolFromString(@"CTXPCServiceInterface"), selector);
  return d.types ? [NSMethodSignature signatureWithObjCTypes:d.types] : nil;
}

- (void)forwardInvocation:(NSInvocation *)invocation {
  // The native protocol has more operations than this read-only bridge. Do
  // not guess arbitrary reply-block signatures or let a missing handler kill
  // every client. End only this call's connection with a real transport error.
  IDCTConnection *peer = [(id)NSClassFromString(@"NSXPCConnection") currentConnection];
  if (peer && ct_method(NSProtocolFromString(@"CTXPCServiceInterface"), invocation.selector).types) {
    [peer invalidate];
    return;
  }
  [super forwardInvocation:invocation];
}

- (instancetype)init {
  if (!(self = [super init])) return nil;
  _queue = dispatch_queue_create("dev.idroid.cellular.native", NULL);
  // Do not reuse another daemon incarnation's routing key. This value is
  // local to the bridge and conveys no hardware/SIM identity or slot count.
  _nextInstance = 1 + arc4random_uniform(INT32_MAX / 2);
  _peers = [NSMutableSet new];
  _subscribers = [NSMutableSet new];
  return self;
}

- (void)currentDataSnapshotLocked:(id)proxy {
  // This is only the selected source lease's routing descriptor, not a SIM,
  // signal or attachment assertion. Validate the native callback's real ABI.
  SEL selector = NSSelectorFromString(@"currentDataServiceDescriptorChanged:");
  struct objc_method_description d = ct_method(
      NSProtocolFromString(@"CoreTelephonyClientDelegateProxyInterface"), selector);
  NSMethodSignature *abi = d.types ? [NSMethodSignature signatureWithObjCTypes:d.types] : nil;
  if (abi.numberOfArguments == 3 && !strcmp(abi.methodReturnType, "v") &&
      !strcmp([abi getArgumentTypeAtIndex:2], "@"))
    ((void (*)(id, SEL, id))objc_msgSend)(proxy, selector, _descriptor);
}

- (void)notifyLocked {
  // These callbacks invalidate the consumer's cached subscription view. They
  // carry no claimed SIM status, carrier, signal or data-attachment values.
  for (IDCTConnection *peer in [_subscribers copy]) {
    id proxy = [peer remoteObjectProxyWithErrorHandler:^(NSError *error) { (void)error; }];
    for (NSString *name in @[@"subscriptionInfoDidChange", @"activeSubscriptionsDidChange"])
      ((void (*)(id, SEL))objc_msgSend)(proxy, NSSelectorFromString(name));
    [self currentDataSnapshotLocked:proxy];
  }
}

- (void)withdrawLocked {
  BOOL hadBinding = _descriptor != nil;
  if (hadBinding) {
    _retiredSession = _source.session;
    _retiredGeneration = _source.watch.current.generation;
    _retiredLease = _source.lease_since;
    _retiredSample = _lastSample;
  }
  _descriptor = _context = nil;
  if (hadBinding) [self notifyLocked];
}

- (BOOL)liveLocked {
  uint64_t now = idroid_line_now();
  if (!now || !_source.session || _source.session <= _closedSession ||
      now >= _source.expires || !idroid_subscription_live(&_source, now) ||
      !idroid_valid_line(_source.watch.current)) {
    [self withdrawLocked];
    return NO;
  }
  return _descriptor && _context;
}

- (void)expire {
  dispatch_sync(_queue, ^{ [self liveLocked]; });
}

- (void)updateSource:(const struct IDroidSubscription *)source {
  struct IDroidSubscription next = source ? *source : (struct IDroidSubscription){0};
  BOOL lost = source == NULL;
  dispatch_sync(_queue, ^{
    if (lost) {
      self->_closedSession = self->_lastSession;
      [self withdrawLocked];
      self->_source = next;
      return;
    }
    // subscribe.c already rejects stale packets. Keep the publication fence
    // here too: an old session/sample can never resurrect a retired identity.
    if (!next.session || next.session <= self->_closedSession ||
        next.session < self->_lastSession ||
        (next.session == self->_lastSession && next.sampled < self->_lastSample)) return;
    BOOL sameSample = next.session == self->_lastSession && next.sampled == self->_lastSample;
    if (sameSample && self->_source.watch.current.generation &&
        (next.watch.current.generation != self->_source.watch.current.generation ||
         next.watch.current.registration != self->_source.watch.current.registration ||
         next.watch.current.technology != self->_source.watch.current.technology ||
         next.lease_since != self->_source.lease_since || next.active_since != self->_source.active_since ||
         next.expires != self->_source.expires)) return;
    if (next.watch.current.generation && next.session == self->_retiredSession &&
        next.watch.current.generation == self->_retiredGeneration &&
        next.lease_since == self->_retiredLease && next.sampled <= self->_retiredSample) return;
    uint64_t now = idroid_line_now();
    BOOL usable = now && now < next.expires && next.lease_since &&
        next.lease_since <= next.sampled && idroid_subscription_live(&next, now) &&
        idroid_valid_line(next.watch.current);
    BOOL same = next.session == self->_source.session &&
                next.watch.current.generation == self->_source.watch.current.generation &&
                next.lease_since == self->_source.lease_since;
    // A transport-accepted renewal can wait on this queue past the old copy's
    // deadline. Consume its still-live lease before considering retirement.
    BOOL timely = usable && same && next.sampled < self->_source.expires;
    if (self->_descriptor && (!same || !usable || (now >= self->_source.expires && !timely)))
      [self withdrawLocked];
    BOOL changed = next.watch.current.registration != self->_source.watch.current.registration ||
                   next.watch.current.technology != self->_source.watch.current.technology;
    self->_lastSession = next.session;
    self->_lastSample = next.sampled;
    self->_source = next;
    if (!usable) {
      [self withdrawLocked];
      // An explicit withdrawal may be newer than the last positive sample.
      // Fence that exact old reply, while allowing the decoder's replacement
      // epoch at this sample and a newer lease accepted after idle retirement.
      if (next.session == self->_retiredSession && next.sampled > self->_retiredSample)
        self->_retiredSample = next.sampled;
      return;
    }
    if (self->_descriptor) {
      if (changed) [self notifyLocked];
      return;
    }
    if (self->_nextInstance == NSIntegerMax) return;
    NSNumber *instance = @(++self->_nextInstance);
    IDCTModel *descriptor = [(id)NSClassFromString(@"CTServiceDescriptor") telephonyDescriptorWithInstance:instance];
    // Use CT's own descriptor/context conversion. The resulting UUID is a
    // local routing key, not an ICCID, IMEI, Apple account or physical SIM ID.
    IDCTModel *context = [(id)NSClassFromString(@"CTXPCServiceSubscriptionContext") contextWithServiceDescriptor:descriptor];
    id roundtrip = [(id)NSClassFromString(@"CTServiceDescriptor") descriptorWithSubscriptionContext:context];
    if (!descriptor || !context || !context.uuid ||
        ![descriptor.instance isEqual:instance] || ![descriptor isEqual:roundtrip]) return;
    self->_descriptor = descriptor;
    self->_context = context;
    [self notifyLocked];
  });
}

- (void)getDescriptorsForDomain:(NSInteger)domain completion:(void (^)(id, NSError *))reply {
  dispatch_async(_queue, ^{
    BOOL live = [self liveLocked];
    if (domain != 1) { reply(nil, ct_error(ENOTSUP)); return; }
    if (!live) { reply(nil, ct_error(ENODATA)); return; }
    id result = [[NSClassFromString(@"CTServiceDescriptorContainer") alloc] initWithDescriptors:@[self->_descriptor]];
    reply(result, result ? nil : ct_error(ENOTSUP));
  });
}

- (void)getCurrentDataSubscriptionContext:(void (^)(id, NSError *))reply {
  dispatch_async(_queue, ^{
    BOOL live = [self liveLocked];
    reply(live ? self->_context : nil, live ? nil : ct_error(ENODATA));
  });
}

- (void)getCurrentDataServiceDescriptor:(void (^)(id, NSError *))reply {
  dispatch_async(_queue, ^{
    BOOL live = [self liveLocked];
    reply(live ? self->_descriptor : nil, live ? nil : ct_error(ENODATA));
  });
}

- (void)getSubscriptionInfo:(void (^)(id, NSError *))reply {
  dispatch_async(_queue, ^{
    if (![self liveLocked]) { reply(nil, ct_error(ENODATA)); return; }
    IDCTModel *info = [NSClassFromString(@"CTXPCServiceSubscriptionInfo") new];
    info.subscriptions = @[self->_context];
    // Only the source's live context is known. Leave SIM validity and other
    // native subscription classifications unset, rather than claiming them.
    reply(info, info ? nil : ct_error(ENOTSUP));
  });
}

- (void)getStewieSupport:(void (^)(id, NSError *))reply {
  reply(nil, ct_error(ENOTSUP));
}

- (BOOL)matchesLocked:(id)context {
  return [context isKindOfClass:NSClassFromString(@"CTServiceDescriptor")] ?
      [context isEqual:_descriptor] :
      [context isKindOfClass:NSClassFromString(@"CTXPCServiceSubscriptionContext")] &&
      [[(IDCTModel *)context uuid] isEqual:_context.uuid] &&
      [(IDCTModel *)context slotID] == _context.slotID;
}

// Current CT clients carry some reads in native CTXPCRequestMessage objects.
// Let that model dispatch to these read-only handlers and wrap its own response;
// do not invent the response class/layout or acknowledge unknown mutations.
- (void)sendRequest:(id)request completionHandler:(void (^)(id, NSError *))reply {
  Class requestClass = NSClassFromString(@"CTXPCRequestMessage");
  SEL perform = NSSelectorFromString(@"performRequestWithHandler:completionHandler:");
  NSMethodSignature *signature = [request methodSignatureForSelector:perform];
  if (!requestClass || ![request isKindOfClass:requestClass] ||
      signature.numberOfArguments != 4 || strcmp(signature.methodReturnType, "v") ||
      strcmp([signature getArgumentTypeAtIndex:2], "@") ||
      strcmp([signature getArgumentTypeAtIndex:3], "@?")) {
    reply(nil, ct_error(ENOTSUP));
    return;
  }
  @try {
    ((void (*)(id, SEL, id, id))objc_msgSend)(request, perform, self, reply);
  } @catch (NSException *error) {
    (void)error;
    reply(nil, ct_error(ENOTSUP));
  }
}

// This is a native request-dispatch handler. On current firmware it is not
// itself a member of the external NSXPC service protocol.
- (void)copyRadioAccessTechnology:(id)context completion:(void (^)(id, NSError *))reply {
  dispatch_async(_queue, ^{
    if (![self liveLocked]) { reply(nil, ct_error(ENODATA)); return; }
    if (![self matchesLocked:context]) { reply(nil, ct_error(ESTALE)); return; }
    NSString *rat = nil;
    if (self->_source.watch.current.registration == IDROID_PS_REGISTERED) {
      if (self->_source.watch.current.technology == IDROID_RAT_LTE) rat = CTRadioAccessTechnologyLTE;
      if (self->_source.watch.current.technology == IDROID_RAT_NR) rat = CTRadioAccessTechnologyNR;
    }
    reply(rat, rat ? nil : ct_error(ENODATA));
  });
}

- (void)getDataStatus:(id)context completion:(void (^)(id, NSError *))reply {
  dispatch_async(_queue, ^{
    if (![self liveLocked]) { reply(nil, ct_error(ENODATA)); return; }
    if (![self matchesLocked:context]) { reply(nil, ct_error(ESTALE)); return; }
    // CTDataStatus includes attachment/roaming booleans. Their default zero
    // would claim observations the source has not made. Unknown stays unknown.
    reply(nil, ct_error(ENODATA));
  });
}

- (void)registerForNotifications:(NSArray *)events completion:(void (^)(NSError *))reply {
  (void)events;
  IDCTConnection *peer = [(id)NSClassFromString(@"NSXPCConnection") currentConnection];
  dispatch_async(_queue, ^{
    if (!peer || ![self->_peers containsObject:peer]) { reply(ct_error(ENOTCONN)); return; }
    // Retire an expired binding before adding the new subscriber: existing
    // peers get the loss, while this peer gets exactly one current snapshot.
    [self liveLocked];
    [self->_subscribers addObject:peer];
    reply(nil);
    id proxy = [peer remoteObjectProxyWithErrorHandler:^(NSError *error) { (void)error; }];
    [self currentDataSnapshotLocked:proxy];
  });
}

- (BOOL)listener:(id)listener shouldAcceptNewConnection:(IDCTConnection *)peer {
  (void)listener;
  if (![IDroidCTService available]) return NO;
  peer.exportedInterface = [(id)NSClassFromString(@"NSXPCInterface") interfaceWithProtocol:NSProtocolFromString(@"CTXPCServiceInterface")];
  peer.remoteObjectInterface = [(id)NSClassFromString(@"NSXPCInterface") interfaceWithProtocol:NSProtocolFromString(@"CoreTelephonyClientDelegateProxyInterface")];
  peer.exportedObject = self;
  __weak IDCTConnection *weakPeer = peer;
  __weak IDroidCTService *weakOwner = self;
  void (^retire)(void) = ^{
    IDroidCTService *owner = weakOwner;
    if (!owner) return;
    dispatch_async(owner->_queue, ^{
      IDCTConnection *connection = weakPeer;
      if (connection) {
        [owner->_subscribers removeObject:connection];
        [owner->_peers removeObject:connection];
      }
    });
  };
  peer.invalidationHandler = retire;
  peer.interruptionHandler = ^{ [weakPeer invalidate]; retire(); };
  dispatch_sync(_queue, ^{ [self->_peers addObject:peer]; });
  [peer resume];
  return YES;
}
@end
