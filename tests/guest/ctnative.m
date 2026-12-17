// SPDX-License-Identifier: GPL-3.0-or-later
// Selected public interface names: tiann/iDroid #2419, 30eb288d,
// guest/telephony/ct_xpc_service.m. Query runtime declarations, not device data.
// This does not register a service, construct a SIM or contact a radio.
#import <Foundation/Foundation.h>
#import <CoreTelephony/CTTelephonyNetworkInfo.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <TargetConditionals.h>
#include "ctprobe.h"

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
  printf("ctnative selector=%s block_reply=%d\n", name, valid);
  return valid;
}

int main(void) {
  if (ct_begin()) return 70;
  @autoreleasepool {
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
    BOOL valid = reply_method(protocol, "getCurrentDataSubscriptionContext:", 3);
    valid &= reply_method(protocol, "getActiveContexts:", 3);
    valid &= reply_method(protocol, "registerForNotifications:completion:", 4);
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
    // The current source has no native subscription identifier, slot or account.
    // Constructor presence alone does not supply a valid mapping for a live line.
    puts("ctnative source_mapping=missing_slot_and_context ui_acceptance=unproven");
    if (!valid) return 73;
    puts("done");
    return 0;
  }
}
