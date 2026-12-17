// SPDX-License-Identifier: GPL-3.0-or-later
// Replay the real main-queue reconciliation without instantiating CT readers.
#define main ctwatch_program_main
#include "../../guest/cellular/idroid-ctwatch.m"
#undef main
#include <objc/runtime.h>
#include <assert.h>
#include "ctprobe.h"

void idroid_follow_lines(void) { abort(); }
static unsigned starts;
static void start_observer(NextCTObserver *self, SEL selector) {
  (void)selector;
  ++starts;
  self.info = (id)[NSObject new];
  self.token = [NSObject new];
}
static void stop_observer(NextCTObserver *self, SEL selector) {
  (void)selector;
  self.info = nil;
  self.token = nil;
}
static void drain(void) { dispatch_sync(dispatch_get_main_queue(), ^{}); }

int main(void) {
  if (ct_begin()) return 70;
  method_setImplementation(class_getInstanceMethod([NextCTObserver class], @selector(start)), (IMP)start_observer);
  method_setImplementation(class_getInstanceMethod([NextCTObserver class], @selector(stop)), (IMP)stop_observer);
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
    @autoreleasepool {
      struct IDroidSubscription line = {.active_since = 1, .expires = idroid_line_now() - 1};
      idroid_subscription_changed(&line, 1);
      drain();
      assert(starts == 0); // First queued startup saw an expired deadline.
      line.expires = idroid_line_now() + NSEC_PER_SEC;
      idroid_subscription_changed(&line, 0);
      drain();
      assert(starts == 1); // A renewal retries the absent observer.
      idroid_subscription_changed(&line, 0);
      drain();
      assert(starts == 1); // It does not restart a current one.
      idroid_subscription_changed(NULL, 1);
      drain();
      idroid_subscription_changed(&line, 0);
      drain();
      assert(starts == 2);
      idroid_subscription_changed(NULL, 1);
      drain();
      puts("ctwatch renewal_reconciliation=accepted");
      puts("done");
      exit(0);
    }
  });
  dispatch_main();
}
