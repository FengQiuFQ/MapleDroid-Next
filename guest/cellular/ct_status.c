// SPDX-License-Identifier: GPL-3.0-or-later

// Explicit opt-in raw CommCenter read endpoint. It does not register a SIM,
// replace CoreTelephony subscription contexts or write a SystemStatus domain.
#include <pthread.h>
#include <dispatch/dispatch.h>

#include "ct_status.h"
#include "activation.h"

extern xpc_connection_t ct_status_listener(const char*, dispatch_queue_t, uint64_t)
    __asm__("_xpc_connection_create_mach_service");

static pthread_mutex_t status_lock = PTHREAD_MUTEX_INITIALIZER;
static struct IDroidSubscription status_source;

void idroid_subscription_changed(const struct IDroidSubscription* source, int changed) {
  (void)changed;
  pthread_mutex_lock(&status_lock);
  status_source = source ? *source : (struct IDroidSubscription){0};
  pthread_mutex_unlock(&status_lock);
}

static void accept_status(xpc_connection_t peer) {
  xpc_connection_set_event_handler(peer, ^(xpc_object_t message) {
    if (xpc_get_type(message) != XPC_TYPE_DICTIONARY) return;
    xpc_object_t reply = xpc_dictionary_create_reply(message);
    if (!reply) return;
    // Order replies with source withdrawal. A blocked client cannot extend
    // the source lease: recheck the actual clock for each request.
    pthread_mutex_lock(&status_lock);
    idroid_ct_status_reply(message, reply, &status_source, idroid_line_now());
    xpc_connection_send_message(peer, reply);
    pthread_mutex_unlock(&status_lock);
    xpc_release(reply);
  });
  xpc_connection_resume(peer);
}

int idroid_ct_status_main(void) {
  if (!idroid_ct_enabled(IDROID_CT_STATUS_ENABLED)) return 0;
  xpc_connection_t listener = ct_status_listener("com.apple.commcenter.xpc", NULL,
                                                XPC_CONNECTION_MACH_SERVICE_LISTENER);
  if (!listener) return 69;
  xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
    if (xpc_get_type(peer) == XPC_TYPE_CONNECTION) accept_status(peer);
  });
  idroid_follow_lines();
  xpc_connection_resume(listener);
  dispatch_main();
}
