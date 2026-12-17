// SPDX-License-Identifier: GPL-3.0-or-later

// Video decoders ask for a worker's scheduling info immediately after pthread_create.
#include <mach/mach.h>
#include <mach/policy.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>

static void* worker(void* arg) {
  atomic_int* stop = arg;
  while (!atomic_load(stop)) usleep(1000);
  return NULL;
}

static int query(thread_t port, int flavor, mach_msg_type_number_t count) {
  thread_info_data_t info;
  return thread_info(port, flavor, info, &count);
}

static void* enter(void* arg) {
  atomic_int* phase = arg;
  return atomic_exchange(phase, 2) == 1 ? arg : NULL;
}

static int held(thread_t port, int expected) {
  thread_basic_info_data_t info;
  mach_msg_type_number_t n = THREAD_BASIC_INFO_COUNT;
  return thread_info(port, THREAD_BASIC_INFO, (thread_info_t)&info, &n) == KERN_SUCCESS &&
         n == THREAD_BASIC_INFO_COUNT && info.run_state == TH_STATE_STOPPED && info.suspend_count == expected;
}

static int suspended(int nested) {
  pthread_t t;
  atomic_int phase = 0;
  if (pthread_create_suspended_np(&t, NULL, enter, &phase)) return 1;
  thread_t port = pthread_mach_thread_np(t);
  if (nested) {
    if (!held(port, 1) || thread_suspend(port) || !held(port, 2)) return 1;
    if (thread_resume(port) || !held(port, 1)) return 1;
    if (query(port, THREAD_SCHED_TIMESHARE_INFO, POLICY_TIMESHARE_INFO_COUNT)) return 1;
  }
  if (atomic_exchange(&phase, 1) || thread_resume(port)) return 1;
  void* result = NULL;
  return pthread_join(t, &result) || result != &phase || atomic_load(&phase) != 2;
}

// Race startup's first wake with a new hold. Keep the worker alive even
// when it wins the race and has already entered guest code.
static int resuspend(void) {
  pthread_t t;
  atomic_int stop = 0;
  if (pthread_create_suspended_np(&t, NULL, worker, &stop)) return 1;
  thread_t port = pthread_mach_thread_np(t);
  if (thread_resume(port) || thread_suspend(port) || !held(port, 1)) return 1;
  atomic_store(&stop, 1);
  return thread_resume(port) || pthread_join(t, NULL);
}

int main(void) {
  for (int i = 0; i < 16; ++i) {
    if (suspended(i & 1) || resuspend()) {
      printf("suspended start failed at iteration %d\n", i);
      return 1;
    }
  }
  for (int i = 0; i < 64; ++i) {
    atomic_int stop = 0;
    pthread_t t;
    if (pthread_create(&t, NULL, worker, &stop)) return 1;
    // Deliberately no worker handshake: the creator must already have a live port.
    thread_t port = pthread_mach_thread_np(t);
    thread_basic_info_data_t basic = {0};
    policy_timeshare_info_data_t share = {0};
    mach_msg_type_number_t nb = THREAD_BASIC_INFO_COUNT, ns = POLICY_TIMESHARE_INFO_COUNT;
    int br = thread_info(port, THREAD_BASIC_INFO, (thread_info_t)&basic, &nb);
    int sr = thread_info(port, THREAD_SCHED_TIMESHARE_INFO, (thread_info_t)&share, &ns);
    int valid = !br && !sr && nb == THREAD_BASIC_INFO_COUNT && ns == POLICY_TIMESHARE_INFO_COUNT &&
                basic.policy == POLICY_TIMESHARE && !basic.suspend_count &&
                share.base_priority > 0 && share.max_priority >= share.base_priority;
    if (!i) {
      valid = valid &&
          query(port, THREAD_BASIC_INFO, THREAD_BASIC_INFO_COUNT - 1) == KERN_INVALID_ARGUMENT &&
          query(port, THREAD_SCHED_TIMESHARE_INFO, POLICY_TIMESHARE_INFO_COUNT - 1) == KERN_INVALID_ARGUMENT &&
          query(port, -1, THREAD_INFO_MAX) == KERN_INVALID_ARGUMENT;
    }
    atomic_store(&stop, 1);
    if (pthread_join(t, NULL)) return 1;
    if (!valid) {
      printf("iteration %d: basic %d/%u timeshare %d/%u\n", i, br, nb, sr, ns);
      return 1;
    }
  }
  puts("done");
  return 0;
}
