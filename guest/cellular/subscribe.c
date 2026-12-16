// SPDX-License-Identifier: GPL-3.0-or-later

// Native Next client. Own a single serial subscription for the lifetime of
// the consumer. Errors retire the entire session, not just its last sample.
#include <dispatch/dispatch.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <xpc/xpc.h>

#include "subscription.h"

extern xpc_connection_t connect_service(const char*, dispatch_queue_t, uint64_t)
    __asm__("_xpc_connection_create_mach_service");

static xpc_connection_t peer;
static struct IDroidSubscription sub;
static uint64_t session;
static dispatch_source_t timer;
static atomic_uint_fast64_t registered_until;

int idroid_line_registered(void) {
  uint64_t until = atomic_load(&registered_until);
  uint64_t now = idroid_line_now();
  return now && now < until;
}

static void retire(void) {
  atomic_store(&registered_until, 0);
  ++session;  // Queued events from this connection cannot revive the line.
  xpc_connection_cancel(peer);
  xpc_release(peer);
  peer = NULL;
  sub = (struct IDroidSubscription){0};
  idroid_line_changed(NULL);
}

static void tick(dispatch_queue_t queue) {
  uint64_t now = idroid_line_now();
  if (peer) {
    if (!idroid_subscription_live(&sub, now)) {
      retire();
    } else if (sub.expires && now >= sub.expires) {
      const struct IDroidCellularLine empty = {0, 0, 0};
      struct IDroidCellularLine events[2];
      sub.expires = 0;
      atomic_store(&registered_until, 0);
      if (idroid_line_update(&sub.watch, empty, events)) idroid_line_changed(&events[0]);
    }
    return;
  }
  if (!now) return;
  peer = connect_service("dev.idroid.cellular", queue, 0);
  if (!peer) {
    idroid_line_changed(NULL);
    exit(69);
  }
  sub.opened = now;
  uint64_t attempt = ++session;
  xpc_connection_set_event_handler(peer, ^(xpc_object_t message) {
    if (attempt != session) return;
    if (xpc_get_type(message) != XPC_TYPE_DICTIONARY) {
      retire();
      // Interruption is recoverable. An invalid endpoint or a rejected
      // requirement must not generate an endless stream of retries.
      if (message != XPC_ERROR_CONNECTION_INTERRUPTED) exit(69);
      return;
    }
    size_t size = 0;
    const void* data = xpc_dictionary_get_data(message, "line", &size);
    struct IDroidCellularLine events[2];
    int n = idroid_receive_line(&sub, data, size, xpc_dictionary_get_uint64(message, "sampled"),
                                idroid_line_now(), events);
    if (n < 0) {
      retire();
      return;
    }
    // Renewals can extend the deadline even when no change event fires.
    if (!n && sub.watch.current.registration == IDROID_PS_REGISTERED)
      atomic_store(&registered_until, sub.expires);
    for (int i = 0; i < n; i++) {
      atomic_store(&registered_until, events[i].registration == IDROID_PS_REGISTERED ? sub.expires : 0);
      idroid_line_changed(&events[i]);
    }
  });
  // Require the provider as well as having it authenticate the subscriber.
  if (xpc_connection_set_peer_entitlement_matches_value_requirement(
          peer, "dev.idroid.cellular.read", XPC_BOOL_TRUE) != 0) {
    xpc_connection_cancel(peer);
    xpc_connection_resume(peer);
    xpc_release(peer);
    idroid_line_changed(NULL);
    exit(77);
  }
  xpc_connection_resume(peer);
  xpc_object_t request = xpc_dictionary_create(NULL, NULL, 0);
  xpc_dictionary_set_uint64(request, "watch", IDROID_WATCH_VERSION);
  xpc_connection_send_message(peer, request);
  xpc_release(request);
}

void idroid_follow_lines(void) {
  dispatch_queue_t queue = dispatch_queue_create("dev.idroid.cellular.client", NULL);
  timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
  dispatch_source_set_event_handler(timer, ^{ tick(queue); });
  dispatch_source_set_timer(timer, DISPATCH_TIME_NOW, NSEC_PER_SEC, NSEC_PER_SEC / 10);
  dispatch_resume(timer);
}
