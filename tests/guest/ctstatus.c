// SPDX-License-Identifier: GPL-3.0-or-later
// Production raw CT receiver and source callback, through real libxpc.
// Test-only dated fixtures, no system service registration or radio access.
#include "../../guest/cellular/ct_status.c"
#include <assert.h>
#include <stdio.h>

static struct IDroidSubscription source;

// The real subscription is not connected from this anonymous-listener test.
void idroid_follow_lines(void) { assert(0); }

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

static void expect_reply(xpc_connection_t peer, const char* operation, const char* field,
                         const char* rat, int error) {
  xpc_object_t reply = query(peer, operation);
  int64_t actual = xpc_dictionary_get_int64(reply, "kError");
  if (actual != error) {
    fprintf(stderr, "ctstatus operation=%s expected_error=%d actual_error=%lld\n",
            operation ? operation : "absent", error, (long long)actual);
    fflush(stderr);
  }
  assert(actual == error);
  const char* value = xpc_dictionary_get_string(reply, field);
  assert(rat ? value && !strcmp(value, rat) : !value);
  // In particular, no SIM identity/readiness, slot, data-attach/active, voice
  // registration, operator, signal level or airplane-mode default is returned.
  assert(xpc_dictionary_get_value(reply, "kError") != NULL);
  assert(xpc_dictionary_get_value(reply, "kCTRegistrationDataAttached") == NULL);
  assert(xpc_dictionary_get_value(reply, "kCTRegistrationDataActive") == NULL);
  assert(xpc_dictionary_get_value(reply, "kSubscriberICCID") == NULL);
  assert(xpc_dictionary_apply(reply, ^bool(const char* key, xpc_object_t value) {
    (void)value;
    return !strcmp(key, "kError") || (rat && !strcmp(key, field));
  }));
  xpc_release(reply);
}

static void expect(xpc_connection_t peer, const char* operation, const char* rat, int error) {
  expect_reply(peer, operation, "kCTRegistrationRadioAccessTechnology", rat, error);
  if (operation && !strcmp(operation, "kGetDataStatus"))
    expect_reply(peer, "kRegistrationGetProperty", "kRegistrationRAT", rat, error);
}

static void sample(uint32_t generation, uint16_t registration, uint16_t technology) {
  uint64_t now = idroid_line_now();
  struct IDroidCellularSample s = {{generation, registration, technology}, generation ? 2000000000 : 0};
  struct IDroidCellularLine events[2];
  assert(idroid_receive_line(&source, &s, sizeof s, now, now, events) >= 0);
  idroid_subscription_changed(&source, 1);
}

int main(void) {
  assert(!idroid_ct_enabled(IDROID_CT_STATUS_ENABLED));
  assert(idroid_ct_status_main() == 0); // No listener or subscription without opt-in.
  xpc_connection_t listener = xpc_connection_create(NULL, NULL);
  xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
    if (xpc_get_type(peer) == XPC_TYPE_CONNECTION) accept_status(peer);
  });
  xpc_connection_resume(listener);
  xpc_endpoint_t endpoint = xpc_endpoint_create(listener);
  xpc_connection_t peer = xpc_connection_create_from_endpoint(endpoint);
  xpc_connection_set_event_handler(peer, ^(xpc_object_t event) { (void)event; });
  xpc_connection_resume(peer);

  expect(peer, "kGetDataStatus", NULL, ENODATA);
  source.opened = idroid_line_now();
  source.session = 1;
  sample(7, IDROID_PS_REGISTERED, IDROID_RAT_LTE);
  expect(peer, "kGetDataStatus", "LTE", 0);
  expect(peer, "kPacketSetPropertyWithReply", NULL, ENOTSUP);
  expect(peer, "kSubscriberGetProperty", NULL, ENOTSUP);
  expect(peer, NULL, NULL, EINVAL);
  expect(peer, "kGetDataStatus", "LTE", 0);

  // The real subscribe.c callback order on a same-RAT data-line change:
  // explicitly withdraw before delivering the replacement generation.
  uint64_t switching = idroid_line_now();
  struct IDroidCellularSample next = {{8, IDROID_PS_REGISTERED, IDROID_RAT_LTE}, 2000000000};
  struct IDroidCellularLine switching_events[2];
  assert(idroid_receive_line(&source, &next, sizeof next, switching, switching, switching_events) == 2);
  struct IDroidSubscription withdrawn = source;
  idroid_revoke_line(&withdrawn);
  idroid_subscription_changed(&withdrawn, 1);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  idroid_subscription_changed(&source, 1);
  expect(peer, "kGetDataStatus", "LTE", 0);

  sample(8, IDROID_PS_UNREGISTERED, IDROID_RAT_UNKNOWN);
  expect(peer, "kGetDataStatus", "NONE", 0);
  sample(0, 0, 0);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  sample(8, IDROID_PS_REGISTERED, IDROID_RAT_NR);
  expect(peer, "kGetDataStatus", "5G", 0);
  sample(8, IDROID_PS_REGISTERED, IDROID_RAT_UNKNOWN);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  sample(8, IDROID_PS_REGISTERED, IDROID_RAT_LTE);
  source.expires = idroid_line_now();
  idroid_subscription_changed(&source, 1);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  sample(8, IDROID_PS_REGISTERED, IDROID_RAT_LTE);
  expect(peer, "kGetDataStatus", "LTE", 0);
  idroid_revoke_line(&source);
  idroid_subscription_changed(&source, 1);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  sample(8, IDROID_PS_REGISTERED, IDROID_RAT_LTE);
  source = (struct IDroidSubscription){0}; // Same action as transport loss.
  idroid_subscription_changed(NULL, 1);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  uint64_t now = source.opened = idroid_line_now();
  source.session = 2;
  struct IDroidCellularSample stale = {{8, IDROID_PS_REGISTERED, IDROID_RAT_LTE}, 2000000000};
  struct IDroidCellularLine events[2];
  assert(idroid_receive_line(&source, &stale, sizeof stale, now - 1, now, events) < 0);
  idroid_subscription_changed(&source, 1);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  sample(9, IDROID_PS_REGISTERED, IDROID_RAT_NR);
  expect(peer, "kGetDataStatus", "5G", 0);
  source.sampled = idroid_line_now() - IDROID_WATCH_TIMEOUT_NS;
  idroid_subscription_changed(&source, 1);
  expect(peer, "kGetDataStatus", NULL, ENODATA);
  xpc_connection_cancel(peer);
  xpc_connection_cancel(listener);
  xpc_release(peer);
  xpc_release(endpoint);
  xpc_release(listener);
  puts("ctstatus: native data/registration RAT replies, unknown fields, revoke, expiry and reconnect ok");
  puts("done");
  return 0;
}
