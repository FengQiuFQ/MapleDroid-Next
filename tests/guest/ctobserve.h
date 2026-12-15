// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>

// Delivery and a usable second read are different outcomes. Never retain
// the first read when the framework withdrew its data before the refresh.
static inline int ct_refresh_result(int window, int reads, int present, int nonempty) {
  if (window) return window;
  if (reads != 2) return 28;
  return !present ? 24 : !nonempty ? 26 : 0;
}

// A nonempty dictionary can belong entirely to a different line.
static inline int ct_active_result(int same, int active, int present, int nonempty, int matched) {
  if (!same) return 29;
  if (!active) return 30;
  if (!present) return 24;
  if (!nonempty) return 26;
  return matched ? 0 : 31;
}

// Run on the main thread. A notification is only an invalidation: its
// object may be a service identifier. Never retain it or read its fields.
static int ct_observe(NSNotificationCenter *center, NSString *name, double seconds,
                      void (^readSnapshot)(void)) {
  if (!center || !name) return 28;
  dispatch_semaphore_t changed = dispatch_semaphore_create(0);
  id token = [center addObserverForName:name object:nil queue:nil usingBlock:^(NSNotification *note) {
    (void)note;
    dispatch_semaphore_signal(changed);
  }];
  if (!token) return 28;
  NSTimer *timer = nil;
  @try {
    readSnapshot();
    // Let main-queue deliveries run. The posting thread never calls back
    // into CoreTelephony. Coalesce a burst into a single independent read.
    // Keep even an otherwise empty command-line run loop alive.
    __block BOOL elapsed = NO;
    timer = [NSTimer scheduledTimerWithTimeInterval:seconds repeats:NO block:^(NSTimer *unused) {
      (void)unused;
      elapsed = YES;
    }];
    NSDate *limit = [NSDate dateWithTimeIntervalSinceNow:seconds + 0.25];
    while (!elapsed && limit.timeIntervalSinceNow > 0)
      if (![[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:limit]) break;
    if (!elapsed) return 28;
    if (dispatch_semaphore_wait(changed, DISPATCH_TIME_NOW)) return 27;
  } @finally {
    [timer invalidate];
    [center removeObserver:token];
  }
  readSnapshot();
  return 0;
}
