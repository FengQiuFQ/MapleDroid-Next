// SPDX-License-Identifier: GPL-3.0-or-later

// Native Next client. Own a single serial subscription for the lifetime of
// the consumer. Errors retire the entire session, not just its last sample.
#include <dispatch/dispatch.h>
#include <stdlib.h>
#include <xpc/xpc.h>

#include "subscription.h"

extern xpc_connection_t connect_service(const char*, dispatch_queue_t, uint64_t)
    __asm__("_xpc_connection_create_mach_service");

static xpc_connection_t peer;
static struct IDroidSubscription sub;
static uint64_t next_session;
static dispatch_source_t timer;

static void retire(void) {
  sub = (struct IDroidSubscription){0};  // Invalidate queued callbacks first.
  xpc_connection_cancel(peer);
  xpc_release(peer);
  peer = NULL;
  idroid_subscription_changed(NULL, 1);
}

static void tick(dispatch_queue_t queue) {
  uint64_t now = idroid_line_now();
  if (peer) {
    if (!idroid_subscription_live(&sub, now)) {
      retire();
    } else if (sub.expires && now >= sub.expires) {
      idroid_revoke_line(&sub);
      idroid_subscription_changed(&sub, 1);
    }
    return;
  }
  if (!now) return;
  peer = connect_service("dev.idroid.cellular", queue, 0);
  if (!peer) {
    idroid_subscription_changed(NULL, 1);
    exit(69);
  }
  sub.opened = now;
  if (!++next_session) ++next_session;
  uint64_t attempt = sub.session = next_session;
  xpc_connection_set_event_handler(peer, ^(xpc_object_t message) {
    if (attempt != sub.session) return;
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
    if (n == 2) {
      // The decoder already installed the replacement. Deliver a separate
      // withdrawal with no access to its line or deadline.
      struct IDroidSubscription withdrawn = sub;
      idroid_revoke_line(&withdrawn);
      idroid_subscription_changed(&withdrawn, 1);
    }
    idroid_subscription_changed(&sub, n != 0);
  });
  // Require the provider as well as having it authenticate the subscriber.
  if (xpc_connection_set_peer_entitlement_matches_value_requirement(
          peer, "dev.idroid.cellular.read", XPC_BOOL_TRUE) != 0) {
    xpc_connection_cancel(peer);
    xpc_connection_resume(peer);
    xpc_release(peer);
    idroid_subscription_changed(NULL, 1);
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
