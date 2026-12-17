// SPDX-License-Identifier: GPL-3.0-or-later

// kernel/sensors.cpp: the location fix kept in the shared arena. Invalid fixes are dropped;
// a fix made before the one kept (providers deliver out of order) does not replace it; the
// age is counted from when Android made the fix (CLOCK_BOOTTIME), a fix from the future
// counting as made now.
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <thread>
#include <unistd.h>

#include "../../guest/cellular/publication.h"
#include "../../kernel/sensors.h"
#include "../../kernel/shm.h"
#include "../../kernel/signals.h"

namespace idroid {
// Force a caught signal just after the pending check, before FUTEX_WAIT.
static bool inject, other_signal;
static std::atomic<int> rechecks{0};
bool guest_signal_has_pending(ThreadHost* th) {
  const bool pending = th->pending_sigs != 0;
  if (inject) {
    inject = false;
    th->pending_sigs = 1;
    if (th->location_wait) shm::wake_all(th->location_wait);
  }
  if (other_signal) {
    other_signal = false;
    // A different reader received the signal. Only its pending bit changed.
    shm::wake_all(th->location_wait);
  }
  ++rechecks;
  return pending;
}

void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
}
[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  abort();
}
}  // namespace idroid

using namespace idroid;

static int failures = 0;

static void check(bool cond, const char* msg) {
  printf("%s: %s\n", msg, cond ? "ok" : "FAILED");
  if (!cond) ++failures;
}

static int64_t boottime_ns() {
  timespec ts;
  clock_gettime(CLOCK_BOOTTIME, &ts);
  return static_cast<int64_t>(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

static sensors::Report report(double latitude, int64_t at) {
  sensors::Report r{};
  r.fix.latitude = latitude;
  r.fix.longitude = 121.0;
  r.fix.horizontal_accuracy = 10;
  r.fix.vertical_accuracy = -1;
  r.fix.speed = -1;
  r.fix.course = -1;
  r.boottime_ns = at;
  return r;
}

// Only protocol ordering, never a CT service, identity or radio. Owner
// epochs and acknowledgements below are local contract test inputs.
static void test_publication(IDroidCellularLine line) {
  IDroidSubscription sub{};
  sub.opened = 1;
  IDroidCellularLine events[2]{};
  IDroidCTPublication state{};
  uint64_t session = 1, now = 2;
  auto sample = [&] {
    sub.session = session;
    IDroidCellularSample report{line, line.generation ? 5000000000ULL : 0};
    return idroid_receive_line(&sub, &report, sizeof report, now, now, events);
  };
  auto step = [&](const IDroidCTOwner* proof, uint64_t ack = 0) {
    return idroid_ct_step(&state, &sub, now, proof, ack);
  };
  IDroidCTOwner owner{session, 1, now, line.generation};
  check(sample() == 1 && step(nullptr) == IDROID_CT_UNMAPPED && !state.ticket,
        "a live Next lease alone issues no CT request");
  check(step(&owner) == IDROID_CT_BIND && step(&owner) == IDROID_CT_WAIT,
        "binding is not a receipt");
  auto bind = state.ticket;
  ++now;
  check(sample() == 0 && step(&owner, bind) == IDROID_CT_ACKED,
        "renewal does not invalidate a matching receipt");
  ++now;
  line.technology = IDROID_RAT_NR;
  check(sample() == 1 && step(&owner) == IDROID_CT_UPDATE && step(&owner, bind) == IDROID_CT_WAIT,
        "a technology update needs its own receipt");
  auto update = state.ticket;
  ++now;
  ++line.generation;
  check(sample() == 2 && !events[0].generation && step(&owner, update) == IDROID_CT_WITHDRAW,
        "same-RAT replacement fences a late update");
  IDroidCTOwner next{session, 2, now, line.generation};
  auto fence = state.ticket;
  check(step(&next, update) == IDROID_CT_WAIT && state.ticket == fence &&
            step(&owner, fence) == IDROID_CT_UNMAPPED,
        "old receipts cannot lift the fence and old proof cannot bind the replacement");
  check(step(&next) == IDROID_CT_BIND, "verified replacement after withdrawal");
  auto pending = state.ticket;
  check(idroid_ct_step(&state, nullptr, now, nullptr, 0) == IDROID_CT_WITHDRAW,
        "transport loss fences even an unacknowledged bind");
  fence = state.ticket;
  ++session;
  sub = {};
  sub.opened = ++now;
  next.active_since = now;  // Isolate the session mismatch.
  check(sample() == 1 && step(&next, pending) == IDROID_CT_WAIT && step(&next, fence) == IDROID_CT_UNMAPPED,
        "same generation on reconnect needs new session proof");
  next.session = session;
  check(step(&next) == IDROID_CT_BIND && step(nullptr) == IDROID_CT_WITHDRAW,
        "revoked ownership is not a positive or negative radio report");
  fence = state.ticket;
  now += 3000000000ULL;
  check(step(&next, fence) == IDROID_CT_IDLE, "do not bind a queued replacement after its deadline");

  sub = {};
  sub.opened = ++now;
  next.session = ++session;
  next.active_since = now;
  check(sample() == 1 && step(&next) == IDROID_CT_BIND, "fresh proof starts a new session");
  bind = state.ticket;
  now += 3000000000ULL;
  check(step(&next, bind) == IDROID_CT_WITHDRAW && step(&next, state.ticket) == IDROID_CT_IDLE,
        "deadline wins over a simultaneous bind receipt");

  sub = {};
  sub.opened = ++now;
  next.session = ++session;
  next.active_since = now;
  check(sample() == 1 && step(&next) == IDROID_CT_BIND && step(&next, state.ticket) == IDROID_CT_ACKED,
        "confirmed owner before a native context change");
  ++next.epoch;
  check(step(&next) == IDROID_CT_WITHDRAW && step(&next) == IDROID_CT_WAIT &&
            step(&next, state.ticket) == IDROID_CT_BIND,
        "changing only the native context still requires a withdrawal receipt");
  ++now;
  line.registration = IDROID_PS_UNREGISTERED;
  line.technology = IDROID_RAT_UNKNOWN;
  check(sample() == 1 && step(&next) == IDROID_CT_WITHDRAW && step(&next, state.ticket) == IDROID_CT_IDLE,
        "an explicit negative report retires the binding");
  ++now;
  line.registration = IDROID_PS_REGISTERED;
  check(sample() == 1 && step(&next) == IDROID_CT_UNMAPPED, "registration loss retires same-line proof");
  next.active_since = now;
  check(step(&next) == IDROID_CT_BIND && state.requested.technology == IDROID_RAT_UNKNOWN,
        "recovery does not inherit a previous radio technology");
  ++now;
  line = {};
  check(sample() == 1 && step(&next) == IDROID_CT_WITHDRAW && step(&next, state.ticket) == IDROID_CT_IDLE,
        "a zero sample withdraws without reporting a radio state");
}

// A short source lease can lapse without hitting the transport timeout.
// A fresh sample may win the race with the expiry timer on the same peer.
static void test_lease_gap(IDroidCellularLine line) {
  IDroidSubscription sub{};
  sub.opened = 1;
  sub.session = 1;
  IDroidCellularSample report{line, 50};
  IDroidCellularLine events[2]{};
  IDroidCTPublication state{};
  IDroidCTOwner owner{1, 1, 10, line.generation};
  auto receive = [&](uint64_t now) {
    return idroid_receive_line(&sub, &report, sizeof report, now, now, events);
  };
  auto step = [&](uint64_t ack) {
    return idroid_ct_step(&state, &sub, sub.sampled, &owner, ack);
  };
  check(receive(10) == 1 && step(0) == IDROID_CT_BIND, "start a short lease");
  auto bind = state.ticket;
  check(receive(40) == 0 && sub.expires == 90 && step(0) == IDROID_CT_WAIT,
        "silent renewal extends the pending operation");
  check(receive(90) == 2 && !events[0].generation && events[1].generation == line.generation &&
            step(bind) == IDROID_CT_WITHDRAW,
        "a late receipt cannot bridge an expired lease on the same line");
  auto fence = state.ticket;
  check(step(bind) == IDROID_CT_WAIT && step(fence) == IDROID_CT_UNMAPPED,
        "the old proof stays invalid after the withdrawal receipt");
  owner.active_since = 90;
  check(step(0) == IDROID_CT_BIND && step(bind) == IDROID_CT_WAIT && step(state.ticket) == IDROID_CT_ACKED,
        "a new lease requires a new bind receipt");
  owner.active_since = 140;
  check(receive(140) == 2 && step(0) == IDROID_CT_WITHDRAW,
        "fresh proof cannot skip retirement of an expired confirmed binding");
  fence = state.ticket;
  idroid_revoke_line(&sub);
  check(!sub.active_since && !sub.expires && !sub.watch.current.generation && sub.sampled == 140 &&
            receive(140) < 0 && step(fence) == IDROID_CT_IDLE,
        "timer withdrawal keeps the replay watermark and retires the lease");
}

static void test_subscription() {
  IDroidSubscription sub{};
  IDroidCellularLine events[2]{}, line{7, IDROID_PS_REGISTERED, IDROID_RAT_LTE};
  test_publication(line);
  test_lease_gap(line);
  IDroidCellularSample snapshot{line, 50};
  sub.opened = 1;
  auto delayed = [&](uint64_t sent, uint64_t now) {
    return idroid_receive_line(&sub, &snapshot, sizeof snapshot, sent, now, events);
  };
  check(delayed(10, 59) == 1 && sub.expires == 60 && events[0].generation == 7,
        "remaining host time includes transport delay");
  check(delayed(60, 110) == 1 && !events[0].generation && !sub.expires && sub.sampled == 60,
        "late delivery withdraws the line without losing transport");
  check(delayed(111, 112) == 1 && events[0].generation == 7 && sub.expires == 161,
        "a fresh sample recovers on the same connection");
  check(delayed(161, 161) == 2 && !events[0].generation && events[1].generation == 7 &&
            sub.expires == 211, "a same-line renewal after expiry reactivates the consumer");
  snapshot.remaining_ns = 0;
  check(delayed(162, 162) < 0 && sub.sampled == 161, "a line requires a source lifetime");
  snapshot.remaining_ns = 5000000001ULL;
  check(delayed(162, 162) < 0 && sub.sampled == 161, "reject excess source lifetime");
  snapshot.line = {};
  snapshot.remaining_ns = 1;
  check(delayed(162, 162) < 0 && sub.sampled == 161, "withdrawal cannot carry a lifetime");
  check(idroid_receive_line(&sub, &line, sizeof line, 162, 162, events) < 0,
        "reject version 2 samples without a lifetime");
  sub = {};
  auto receive = [&](uint64_t sent, uint64_t now) {
    IDroidCellularSample report{line, line.generation ? 5000000000ULL : 0};
    return idroid_receive_line(&sub, &report, sizeof report, sent, now, events);
  };
  sub.opened = 1;
  check(receive(3000000001ULL, 3000000001ULL) < 0 && !sub.sampled,
        "a late first response cannot revive a timed-out session");
  check(receive(1, 1) == 1 && receive(2, 2) == 0 && sub.sampled == 2 &&
            sub.expires == 3000000002ULL,
        "a stable subscriber sees a single event but renews liveness");
  check(receive(2, 3) < 0 && receive(4, 3) < 0 && receive(3, 3000000003ULL) < 0 && sub.sampled == 2,
        "replay, future and late packets cannot renew");
  check(receive(3000000002ULL, 3000000002ULL) < 0 && !idroid_line_fresh(sub.sampled, 3000000002ULL),
        "three seconds of silence requires a new connection even on a fresh arrival");
  sub = {};
  sub.opened = 4;
  check(receive(3, 4) < 0 && !sub.sampled, "pre-connect sample rejected");
  check(receive(4, 4) == 1 && events[0].generation == 7, "reconnect re-delivers unchanged line");
  ++line.generation;
  check(receive(5, 5) == 2 && !events[0].generation && events[1].generation == 8,
        "same-RAT subscription switch revokes first");
  line.registration = IDROID_PS_UNREGISTERED;
  check(receive(6, 6) < 0 && idroid_receive_line(&sub, &line, sizeof line - 1, 6, 6, events) < 0,
        "bad or truncated record retires transport");
  line = {};
  check(receive(7, 7) == 1 && !events[0].generation && receive(8, 8) == 0, "withdrawal is not an error");
}

static void test_line() {
  IDroidLineWatch watch{};
  IDroidCellularSample sample{};
  auto& line = sample.line;
  IDroidCellularLine events[2]{};
  int64_t now = boottime_ns() / 1000000;
  check(!sensors::active_line(&sample) && idroid_line_update(&watch, line, events) == 1 &&
            !events[0].generation, "initial absence explicitly withdraws");
  auto send = [&](sensors::LineReport report) {
    sensors::report_line(report);
    sensors::active_line(&sample);
    return idroid_line_update(&watch, line, events);
  };
  sensors::LineReport lte{now, {77, IDROID_PS_REGISTERED, IDROID_RAT_LTE}};
  check(send(lte) == 1 && line.generation != 0 && line.generation != 77 &&
            events[0].technology == IDROID_RAT_LTE, "publish without forwarding the watch serial");
  check(sample.remaining_ns && sample.remaining_ns <= 5000000000ULL, "host bounds the source lifetime");
  uint32_t old = line.generation;
  check(send(lte) == 0, "renewal without duplicate delivery");
  check(send({now, {77, IDROID_PS_REGISTERED, IDROID_RAT_NR}}) == 1 && line.generation == old &&
            events[0].technology == IDROID_RAT_NR, "same-line RAT change");
  check(send({now, {78, IDROID_PS_REGISTERED, IDROID_RAT_NR}}) == 2 && !events[0].generation &&
            events[1].generation && events[1].generation != old, "same RAT: revoke before rebind");
  check(send({now, {78, IDROID_PS_REGISTERED, IDROID_RAT_UNKNOWN}}) == 1 &&
            events[0].registration == IDROID_PS_REGISTERED && !events[0].technology, "unknown RAT");
  check(send({now, {78, IDROID_PS_UNREGISTERED, 0}}) == 1 && events[0].registration == IDROID_PS_UNREGISTERED,
        "explicit loss differs from no observation");
  check(send({now, {78, IDROID_PS_UNREGISTERED, IDROID_RAT_NR}}) == 1 && !events[0].generation,
        "reject RAT without registration");
  check(send({now, {0, IDROID_PS_REGISTERED, 0}}) == 0 && send({now, {78, 3, 0}}) == 0 &&
            send({now, {78, IDROID_PS_REGISTERED, 3}}) == 0, "drop unknown codes and zero serial");
  check(send(lte) == 1 && send({now - 5000, lte.line}) == 1 && !line.generation, "stale lease withdraws");
  check(send(lte) == 1 && send({now + 60000, lte.line}) == 1 && !line.generation, "reject future lease");
  send(lte);
  old = line.generation;
  check(send({}) == 1 && !line.generation && send({}) == 0 && send(lte) == 1 &&
            line.generation && line.generation != old, "EOF and same-serial reconnect");
  IDroidLineWatch reconnected{};
  check(idroid_line_update(&reconnected, line, events) == 1 && events[0].generation == line.generation,
        "new peer gets current snapshot without waiting for a change");
  lte.checked_ms = boottime_ns() / 1000000 - 4000;
  send(lte);
  check(sample.remaining_ns > 0 && sample.remaining_ns <= 1000000000ULL,
        "a four-second-old ownership check has at most one second left");
  sensors::report_line({});
  check(!sensors::active_line(&sample) && !sample.remaining_ns, "withdrawal also clears lifetime");
}

int main() {
  shm::init();
  sensors::init();
  test_line();
  test_subscription();
  sensors::Fix f;
  uint32_t generation = 0;
  int64_t age = 0;
  check(!sensors::location(&f, &generation, &age), "no fix before the first");

  sensors::Report bad = report(91, boottime_ns());
  sensors::report_location(bad);
  check(!sensors::location(&f, &generation, &age), "a latitude past 90 is dropped");

  const int64_t now = boottime_ns();
  sensors::report_location(report(10, now - 30 * 1000000000LL));
  check(sensors::location(&f, &generation, &age) && generation == 1 && f.latitude == 10,
        "the first fix is kept");
  check(age >= 30000 && age < 40000, "its age counts from when Android made it");

  sensors::report_location(report(20, now - 10 * 1000000000LL));
  check(sensors::location(&f, &generation, &age) && generation == 2 && f.latitude == 20,
        "a newer fix replaces it");

  sensors::report_location(report(30, now - 20 * 1000000000LL));
  check(sensors::location(&f, &generation, &age) && generation == 2 && f.latitude == 20,
        "an older fix delivered later does not");

  sensors::report_location(report(40, boottime_ns() + 3600 * 1000000000LL));
  check(sensors::location(&f, &generation, &age) && generation == 3 && f.latitude == 40 && age < 5000,
        "a fix from the future counts as made now");

  // wait_location times out cleanly when generation has not advanced.
  sensors::Fix wf{};
  uint32_t wgen = 0;
  int64_t wage = 0;
  check(!sensors::wait_location(3, 20, &wf, &wgen, &wage),
        "wait_location returns false on timeout without new fix");

  // wait_location wakes immediately via futex when a fresh fix arrives (well before timeout).
  const int64_t wait_start_ns = boottime_ns();
  std::thread poster([] {
    usleep(30000);
    sensors::report_location(report(31.2304, boottime_ns()));
  });
  bool woke = sensors::wait_location(3, 1500, &wf, &wgen, &wage);
  const int64_t elapsed_ms = (boottime_ns() - wait_start_ns) / 1000000;
  poster.join();
  check(woke && wgen == 4 && wf.latitude > 31.23 && wf.latitude < 31.24 && elapsed_ms < 500,
        "wait_location wakes via futex on fresh report before timeout");

  // A report can arrive after the guest reads a generation but before it
  // calls the blocking sysctl. A zero timeout must still see that report.
  check(sensors::wait_location(3, 0, &wf, &wgen, &wage) && wgen == 4,
        "wait_location sees a fix published before waiting");
  check(!sensors::wait_location(4, 0, &wf, &wgen, &wage),
        "wait_location does not replay a consumed generation");

  ThreadHost th{};
  inject = true;
  const int64_t start = boottime_ns();
  check(!sensors::wait_location(4, 1500, &wf, &wgen, &wage, &th) && !inject &&
            th.pending_sigs && !th.location_wait && boottime_ns() - start < 500000000,
        "signal between pending check and sleep invalidates the wait");
  const int64_t retry = boottime_ns();
  check(!sensors::wait_location(4, 1500, &wf, &wgen, &wage, &th) && !th.location_wait &&
            boottime_ns() - retry < 500000000,
        "a signal already pending prevents the wait");
  check(sensors::location(&wf, &wgen, &wage) && wgen == 4,
        "signal wake did not publish a new location");

  th.pending_sigs = 0;
  other_signal = true;
  rechecks = 0;
  std::thread next([] {
    // Force the unrelated wake before publication, even on a busy runner.
    // Bound the handshake so a lost wake fails the test instead of hanging it.
    const auto deadline = boottime_ns() + 2000000000LL;
    while (rechecks.load() < 2 && boottime_ns() < deadline) usleep(1000);
    sensors::report_location(report(42, boottime_ns()));
  });
  check(sensors::wait_location(4, 1500, &wf, &wgen, &wage, &th) && wgen == 5 &&
            !th.location_wait && rechecks >= 2,
        "another reader's signal does not end the wait before a fix");
  next.join();
  other_signal = true;
  rechecks = 0;
  check(!sensors::wait_location(5, 30, &wf, &wgen, &wage, &th) && rechecks >= 2 &&
            !th.location_wait, "another reader's signal preserves the timeout");

  if (failures) {
    printf("%d failed\n", failures);
    return 1;
  }
  printf("done\n");
  return 0;
}
