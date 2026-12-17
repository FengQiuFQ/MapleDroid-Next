// SPDX-License-Identifier: GPL-3.0-or-later
// Production raw CT reply handler, through real libxpc on macOS and ikernel.
// Test-only dated fixtures, no system service registration or radio access.
#include "../../guest/cellular/ct_status.h"
#include <assert.h>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <stdio.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct IDroidSubscription source;
static uint64_t now;

static xpc_object_t query(xpc_connection_t peer, const char* operation) {
  xpc_object_t request = xpc_dictionary_create(NULL, NULL, 0);
  if (operation) xpc_dictionary_set_string(request, "kRequest", operation);
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  __block xpc_object_t reply = NULL;
  xpc_connection_send_message_with_reply(peer, request, dispatch_get_global_queue(0, 0), ^(xpc_object_t r) {
    reply = xpc_retain(r);
    dispatch_semaphore_signal(done);
  });
  assert(!dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)));
  xpc_release(request);
  dispatch_release(done);
  assert(xpc_get_type(reply) == XPC_TYPE_DICTIONARY);
  return reply;
}

static void expect(xpc_connection_t peer, const char* operation, const char* rat, int error) {
  xpc_object_t reply = query(peer, operation);
  assert(xpc_dictionary_get_int64(reply, "kError") == error);
  const char* value = xpc_dictionary_get_string(reply, "kCTRegistrationRadioAccessTechnology");
  assert(rat ? value && !strcmp(value, rat) : !value);
  // In particular, no SIM identity/readiness, slot, data-attach/active, voice
  // registration, operator, signal level or airplane-mode default is returned.
  assert(xpc_dictionary_get_value(reply, "kError") != NULL);
  assert(xpc_dictionary_get_value(reply, "kCTRegistrationDataAttached") == NULL);
  assert(xpc_dictionary_get_value(reply, "kCTRegistrationDataActive") == NULL);
  assert(xpc_dictionary_get_value(reply, "kSubscriberICCID") == NULL);
  assert(xpc_dictionary_apply(reply, ^bool(const char* key, xpc_object_t value) {
    (void)value;
    return !strcmp(key, "kError") || (rat && !strcmp(key, "kCTRegistrationRadioAccessTechnology"));
  }));
  xpc_release(reply);
}

static void sample(uint32_t generation, uint16_t registration, uint16_t technology) {
  pthread_mutex_lock(&lock);
  now += 1000000;
  struct IDroidCellularSample s = {{generation, registration, technology}, generation ? 2000000000 : 0};
  struct IDroidCellularLine events[2];
  assert(idroid_receive_line(&source, &s, sizeof s, now, now, events) >= 0);
  pthread_mutex_unlock(&lock);
}

int main(void) {
  xpc_connection_t listener = xpc_connection_create(NULL, NULL);
  xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
    if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
    xpc_connection_set_event_handler(peer, ^(xpc_object_t message) {
      assert(xpc_get_type(message) == XPC_TYPE_DICTIONARY);
      xpc_object_t reply = xpc_dictionary_create_reply(message);
      assert(reply);
      pthread_mutex_lock(&lock);
      idroid_ct_status_reply(message, reply, &source, now);
      xpc_connection_send_message(peer, reply);
      pthread_mutex_unlock(&lock);
      xpc_release(reply);
    });
    xpc_connection_resume(peer);
  });
  xpc_connection_resume(listener);
  xpc_endpoint_t endpoint = xpc_endpoint_create(listener);
  xpc_connection_t peer = xpc_connection_create_from_endpoint(endpoint);
  xpc_connection_set_event_handler(peer, ^(xpc_object_t event) { (void)event; });
  xpc_connection_resume(peer);

  expect(peer, "kGetDataStatus", NULL, ENODATA);
  pthread_mutex_lock(&lock);
  now = idroid_line_now();
  source.opened = now;
  source.session = 1;
  pthread_mutex_unlock(&lock);
  sample(7, IDROID_PS_REGISTERED, IDROID_RAT_LTE);
  expect(peer, "kGetDataStatus", "LTE", 0);
  expect(peer, "kPacketSetPropertyWithReply", NULL, ENOTSUP);
  expect(peer, "kSubscriberGetProperty", NULL, ENOTSUP);
  expect(peer, NULL, NULL, EINVAL);
  expect(peer, "kGetDataStatus", "LTE", 0);

  sample(7, IDROID_PS_UNREGISTERED, IDROID_RAT_UNKNOWN);
  expect(peer, "kGetDataStatus", "NONE", 0);
  sample(0, 0, 0);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  sample(8, IDROID_PS_REGISTERED, IDROID_RAT_NR);
  expect(peer, "kGetDataStatus", "5G", 0);
  sample(8, IDROID_PS_REGISTERED, IDROID_RAT_UNKNOWN);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  sample(8, IDROID_PS_REGISTERED, IDROID_RAT_LTE);
  pthread_mutex_lock(&lock);
  now = source.expires;
  pthread_mutex_unlock(&lock);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  sample(8, IDROID_PS_REGISTERED, IDROID_RAT_LTE);
  expect(peer, "kGetDataStatus", "LTE", 0);
  pthread_mutex_lock(&lock);
  idroid_revoke_line(&source);
  pthread_mutex_unlock(&lock);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  sample(8, IDROID_PS_REGISTERED, IDROID_RAT_LTE);
  pthread_mutex_lock(&lock);
  source = (struct IDroidSubscription){0}; // Same action as transport loss.
  pthread_mutex_unlock(&lock);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  pthread_mutex_lock(&lock);
  source.opened = ++now;
  source.session = 2;
  struct IDroidCellularSample stale = {{8, IDROID_PS_REGISTERED, IDROID_RAT_LTE}, 2000000000};
  struct IDroidCellularLine events[2];
  assert(idroid_receive_line(&source, &stale, sizeof stale, now - 1, now, events) < 0);
  pthread_mutex_unlock(&lock);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  sample(9, IDROID_PS_REGISTERED, IDROID_RAT_NR);
  expect(peer, "kGetDataStatus", "5G", 0);
  pthread_mutex_lock(&lock);
  now = source.sampled + IDROID_WATCH_TIMEOUT_NS;
  pthread_mutex_unlock(&lock);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  xpc_connection_cancel(peer);
  xpc_connection_cancel(listener);
  xpc_release(peer);
  xpc_release(endpoint);
  xpc_release(listener);
  puts("ctstatus: native XPC RAT replies, unknown fields, revoke, expiry and reconnect ok");
  puts("done");
  return 0;
}
