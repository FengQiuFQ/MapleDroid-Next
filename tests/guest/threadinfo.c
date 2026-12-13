// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <mach/policy.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

static void check_queue(void* queue) {
  thread_t port = pthread_mach_thread_np(pthread_self());
  thread_identifier_info_data_t id;
  mach_msg_type_number_t count = THREAD_IDENTIFIER_INFO_COUNT;
  assert(thread_info(port, THREAD_IDENTIFIER_INFO, (thread_info_t)&id, &count) == KERN_SUCCESS);
  uint64_t tid;
  assert(pthread_threadid_np(NULL, &tid) == 0);
  assert(count == THREAD_IDENTIFIER_INFO_COUNT && id.thread_id == tid);
  assert(id.thread_handle && id.dispatch_qaddr);
  assert(*(void**)(uintptr_t)id.dispatch_qaddr == queue);
}

static void check(int flavor, mach_msg_type_number_t size, kern_return_t expected) {
  thread_t port = pthread_mach_thread_np(pthread_self());
  thread_info_data_t info;
  mach_msg_type_number_t count = size - 1;
  assert(thread_info(port, flavor, info, &count) == KERN_INVALID_ARGUMENT);
  count = size;
  assert(thread_info(port, flavor, info, &count) == expected);
  if (expected == KERN_SUCCESS) assert(count == size);
}

int main(void) {
  dispatch_queue_t queue = dispatch_queue_create("idroid.threadinfo", DISPATCH_QUEUE_SERIAL);
  dispatch_sync_f(queue, queue, check_queue);
  dispatch_release(queue);
  check(THREAD_BASIC_INFO, THREAD_BASIC_INFO_COUNT, KERN_SUCCESS);
  check(THREAD_IDENTIFIER_INFO, THREAD_IDENTIFIER_INFO_COUNT, KERN_SUCCESS);
  check(THREAD_EXTENDED_INFO, THREAD_EXTENDED_INFO_COUNT, KERN_SUCCESS);
  check(THREAD_SCHED_TIMESHARE_INFO, POLICY_TIMESHARE_INFO_COUNT, KERN_SUCCESS);
  check(THREAD_SCHED_RR_INFO, POLICY_RR_INFO_COUNT, KERN_INVALID_POLICY);
  check(THREAD_SCHED_FIFO_INFO, POLICY_FIFO_INFO_COUNT, KERN_INVALID_POLICY);
  puts("done");
  return 0;
}
