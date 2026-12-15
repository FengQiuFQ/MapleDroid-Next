// SPDX-License-Identifier: GPL-3.0-or-later

// On-demand Next service, not a CommCenter endpoint. A subscriber sends
// {watch: uint64(1)} once. Each event carries {line: data(8)}. It must discard
// the binding on interruption, reconnect and subscribe from scratch.
#include <dispatch/dispatch.h>
#include <sys/sysctl.h>
#include <xpc/xpc.h>

#include "binding.h"

extern xpc_connection_t mach_listener(const char*, dispatch_queue_t, uint64_t)
    __asm__("_xpc_connection_create_mach_service");

static void refresh(xpc_connection_t peer, struct IDroidLineWatch* watch) {
  struct IDroidCellularLine line = {0}, events[2];
  _Static_assert(sizeof line == 8, "Next cellular ABI");
  size_t size = sizeof line;
  if (sysctlbyname(IDROID_CELLULAR_NAME, &line, &size, NULL, 0) || size != sizeof line)
    line = (struct IDroidCellularLine){0};
  int count = idroid_line_update(watch, line, events);
  for (int i = 0; i < count; i++) {
    xpc_object_t event = xpc_dictionary_create(NULL, NULL, 0);
    xpc_dictionary_set_data(event, "line", &events[i], sizeof events[i]);
    xpc_connection_send_message(peer, event);
    xpc_release(event);
  }
}

static void accept_watch(xpc_connection_t peer) {
  // Require the Next consumer's own signed entitlement before accepting
  // its first message. No Apple daemon, ordinary app or QA tool is opted in.
  xpc_connection_set_target_queue(peer, dispatch_get_main_queue());
  __block dispatch_source_t timer = NULL;
  xpc_connection_set_event_handler(peer, ^(xpc_object_t request) {
    if (timer || xpc_get_type(request) != XPC_TYPE_DICTIONARY ||
        xpc_dictionary_get_uint64(request, "watch") != 1) {
      if (timer) {
        dispatch_source_cancel(timer);
        dispatch_release(timer);
        timer = NULL;
      }
      xpc_connection_cancel(peer);
      return;
    }
    // Only sample while subscribed. The kernel expires evidence against
    // BOOTTIME; a late timer never extends the lease.
    timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    __block struct IDroidLineWatch watch = {0};
    xpc_retain(peer);
    dispatch_source_set_cancel_handler(timer, ^{ xpc_release(peer); });
    dispatch_source_set_event_handler(timer, ^{ refresh(peer, &watch); });
    dispatch_source_set_timer(timer, DISPATCH_TIME_NOW, NSEC_PER_SEC, NSEC_PER_SEC / 10);
    dispatch_resume(timer);
  });
  if (xpc_connection_set_peer_entitlement_matches_value_requirement(
          peer, "dev.idroid.cellular.consume", XPC_BOOL_TRUE) != 0)
    xpc_connection_cancel(peer);
  xpc_connection_resume(peer);
}

int main(void) {
  xpc_connection_t listener = mach_listener("dev.idroid.cellular", dispatch_get_main_queue(),
                                            XPC_CONNECTION_MACH_SERVICE_LISTENER);
  if (!listener) return 1;
  xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
    if (xpc_get_type(peer) == XPC_TYPE_CONNECTION) accept_watch(peer);
  });
  xpc_connection_resume(listener);
  dispatch_main();
}
