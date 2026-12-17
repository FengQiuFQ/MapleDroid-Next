// SPDX-License-Identifier: GPL-3.0-or-later
// Explicitly started Next client, not a CT publisher. Only subscribe to the
// native data-service view while there is a live registered PS observation.
// Never expose a service key, carry a RAT across a withdrawal, or treat an
// existing CT entry as proof that it belongs to Android's active line.
#import <CoreTelephony/CTTelephonyNetworkInfo.h>
#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>
#include <stdatomic.h>
#include <stdio.h>

#include "subscription.h"

static atomic_uint_fast64_t revision;
static atomic_uint_fast64_t registered_until;

static int idroid_line_registered(void) {
  uint64_t until = atomic_load(&registered_until);
  uint64_t now = idroid_line_now();
  return now && now < until;
}

@interface NextCTObserver : NSObject <CTTelephonyNetworkInfoDelegate> {
  atomic_uint_fast64_t _nativeChange;
}
@property(nonatomic) uint64_t generation;
@property(nonatomic, strong) CTTelephonyNetworkInfo *info;
@property(nonatomic, strong) id token;
@end

@implementation NextCTObserver
- (BOOL)current {
  return self.info && self.token && idroid_line_registered() && self.generation == atomic_load(&revision);
}

- (void)refresh {
  if (![self current]) return;
  @try {
    uint64_t reading = atomic_load(&_nativeChange);
    NSString *key = self.info.dataServiceIdentifier;
    NSString *entry = key.length ? [self.info.serviceCurrentRadioAccessTechnology objectForKey:key] : nil;
    NSString *after = self.info.dataServiceIdentifier;
    if (![self current]) return;
    if (reading != atomic_load(&_nativeChange) || (key != after && ![key isEqualToString:after]))
      puts("ct=changed");
    else if (!key.length) puts("ct=no-active-key");
    else puts(entry.length ? "ct=entry-unmapped" : "ct=no-active-entry");
  } @catch (id exception) {
    if ([self current]) puts("ct=unavailable");
  }
}

- (void)invalidate {
  // CT can change twice within a single read, including back to the same key.
  uint64_t serial = atomic_fetch_add(&_nativeChange, 1) + 1;
  dispatch_async(dispatch_get_main_queue(), ^{
    if (serial == atomic_load(&self->_nativeChange)) [self refresh];
  });
}

- (void)dataServiceIdentifierDidChange:(NSString *)identifier {
  (void)identifier;
  [self invalidate];
}

- (void)start {
  atomic_init(&_nativeChange, 0);
  self.info = [[CTTelephonyNetworkInfo alloc] init];
  if (!self.info || self.info.delegate) {
    puts("ct=unavailable");
    return;
  }
  __weak NextCTObserver *observer = self;
  self.token = [NSNotificationCenter.defaultCenter
      addObserverForName:CTServiceRadioAccessTechnologyDidChangeNotification object:nil
      queue:nil usingBlock:^(NSNotification *note) {
        (void)note;
        [observer invalidate];
      }];
  if (!self.token) {
    puts("ct=unavailable");
    return;
  }
  self.info.delegate = self;
  [self refresh];
}

- (void)stop {
  if (self.token) [NSNotificationCenter.defaultCenter removeObserver:self.token];
  if (self.info.delegate == self) self.info.delegate = nil;
}
@end

// Invalidate immediately on the serial transport queue, even if a CT read
// on the main thread has not returned. Late callbacks check the same revision.
void idroid_subscription_changed(const struct IDroidSubscription *source, int changed) {
  const struct IDroidCellularLine *line = source ? &source->watch.current : NULL;
  int registered = source && source->active_since;
  // Invalidate the old observer before publishing a replacement deadline.
  // A heartbeat only refreshes the deadline, without restarting CT.
  uint64_t next = changed ? atomic_fetch_add(&revision, 1) + 1 : atomic_load(&revision);
  atomic_store(&registered_until, registered ? source->expires : 0);
  if (changed) puts(!line ? "feed=lost" : !line->generation ? "feed=withdrawn" :
       registered ? "feed=registered" : "feed=not-registered");
  dispatch_async(dispatch_get_main_queue(), ^{
    static NextCTObserver *observer;
    @autoreleasepool {
      // A previous startup can have missed a renewal while reading an old
      // deadline. Heartbeats retry absent observers, leaving a current one.
      if (!changed && [observer current]) return;
      [observer stop];
      observer = nil;
      if (!registered || !idroid_line_registered() || next != atomic_load(&revision)) return;
      observer = [NextCTObserver new];
      observer.generation = next;
      @try {
        [observer start];
      } @catch (id exception) {
        [observer stop];
        observer = nil;
        if (idroid_line_registered() && next == atomic_load(&revision)) puts("ct=unavailable");
      }
    }
  });
}

int main(int argc, char **argv) {
  if (argc != 2 || strcmp(argv[1], "--follow")) return 64;
  setbuf(stdout, NULL);
  idroid_follow_lines();
  dispatch_main();
}
