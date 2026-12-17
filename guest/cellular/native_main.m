// SPDX-License-Identifier: GPL-3.0-or-later
#import "native_service.h"
#include "activation.h"

// NSXPCListener is present in the guest runtime but hidden by the iOS SDK.
@interface IDCTNativeListener : NSObject
- (id)initWithMachServiceName:(NSString *)name;
@property(weak) id delegate;
- (void)resume;
@end

static IDroidCTService *owner;

void idroid_subscription_changed(const struct IDroidSubscription *source, int changed) {
  (void)changed;
  @autoreleasepool { [owner updateSource:source]; }
}

int main(int argc, char **argv) {
  (void)argv;
  if (argc != 1) return 64;
  if (!idroid_ct_enabled(IDROID_CT_NATIVE_ENABLED)) return 0;
  @autoreleasepool {
    if (![IDroidCTService available]) return 69;
    owner = [IDroidCTService new];
    IDCTNativeListener *listener = [(id)[NSClassFromString(@"NSXPCListener") alloc]
        initWithMachServiceName:@"com.apple.commcenter.coretelephony.xpc"];
    if (!listener) return 69;
    [listener setDelegate:owner];
    [listener resume];
    idroid_follow_lines();
    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0,
                                                     dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0));
    dispatch_source_set_event_handler(timer, ^{ @autoreleasepool { [owner expire]; } });
    dispatch_source_set_timer(timer, DISPATCH_TIME_NOW, NSEC_PER_SEC / 10, NSEC_PER_SEC / 100);
    dispatch_resume(timer);
    [[NSRunLoop currentRunLoop] run];
    dispatch_source_cancel(timer);
  }
  return 0;
}
