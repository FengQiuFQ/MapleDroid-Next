// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise Foundation delivery on macOS or in a standalone guest, without
// loading CoreTelephony or posting to the system's notification center.
#include "ctobserve.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
  @autoreleasepool {
    // Only the numeric contract; no system notification or subscription.
    assert(ct_active_result(1, 1, 1, 1, 1) == 0);
    assert(ct_active_result(0, 1, 1, 1, 1) == 29);
    assert(ct_active_result(1, 0, 1, 1, 0) == 30);
    assert(ct_active_result(1, 1, 0, 0, 0) == 24);
    assert(ct_active_result(1, 1, 1, 0, 0) == 26);
    assert(ct_active_result(1, 1, 1, 1, 0) == 31);

    NSNotificationCenter *local = [[NSNotificationCenter alloc] init];
    NSString *name = @"dev.idroid.tests.invalidation";
    __block int reads = 0;
    int status = ct_observe(local, name, 0.1, ^{
      if (++reads == 1) {
        dispatch_async(dispatch_get_main_queue(), ^{
          [local postNotificationName:name object:nil];
          [local postNotificationName:name object:nil];
        });
      }
    });
    assert(status == 0 && reads == 2);
    assert(ct_refresh_result(status, reads, 0, 0) == 24);
    assert(ct_refresh_result(status, reads, 1, 0) == 26);
    assert(ct_refresh_result(status, reads, 1, 1) == 0);
    assert(ct_refresh_result(status, 1, 1, 1) == 28);

    // A synchronous invalidation during the initial read must not be lost
    // or cause a reentrant getter on the notification's posting thread.
    reads = 0;
    status = ct_observe(local, name, 0.1, ^{
      if (++reads == 1) {
        [local postNotificationName:name object:nil];
        assert(reads == 1);
      }
    });
    assert(status == 0 && reads == 2);

    reads = 0;
    status = ct_observe(local, name, 0.1, ^{
      ++reads;
      [local postNotificationName:@"dev.idroid.tests.other" object:nil];
    });
    assert(status == 27 && reads == 1);
    assert(ct_refresh_result(status, reads, 1, 1) == 27);
    assert(ct_refresh_result(28, reads, 1, 1) == 28);
    assert(ct_observe(nil, name, 0.1, ^{ ++reads; }) == 28 && reads == 1);
    // A data-service invalidation alone must trigger the second read.
    // The initial valid read must never mask a withdrawn active line.
    __block CTInvalidate invalidate;
    __block int current;
    reads = 0;
    status = ct_observe_changes(local, name, 0.1, ^(CTInvalidate changed) {
      invalidate = changed;
    }, ^{
      if (++reads == 1) {
        current = ct_active_result(1, 1, 1, 1, 1);
        invalidate();
      } else {
        current = ct_active_result(1, 0, 1, 1, 0);
      }
    });
    assert(status == 0 && reads == 2 && current == 30);

    // Even a matching key is inconclusive if another change arrives mid-read.
    reads = 0;
    status = ct_observe_changes(local, name, 0.1, ^(CTInvalidate changed) {
      invalidate = changed;
    }, ^{
      if (++reads == 1) invalidate();
      else [local postNotificationName:name object:nil];
    });
    assert(status == 29 && reads == 2);
    puts("done");
  }
  return 0;
}
