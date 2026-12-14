// SPDX-License-Identifier: GPL-3.0-or-later
// One operation per isolated process. Never report a port name or a payload.
#pragma once
#include <mach/mach.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void ct_timeout(int sig) {
  (void)sig;
  // Covers setup, calls, result inspection and teardown, not just IPC.
  static const char line[] = "ct timeout ipc_reply=unproven deadline=process\n";
  (void)write(1, line, sizeof(line) - 1);
  _exit(124);
}

static int ct_begin(void) {
  setbuf(stdout, NULL);
  if (signal(SIGALRM, ct_timeout) == SIG_ERR) return 70;
  alarm(5);
  return 0;
}

// Next kernel/ipc.cpp special_port_get can succeed with a null name.
// The caller owns the returned right. No bootstrap server is created here.
static int ct_bootstrap(mach_port_t *bp) {
  kern_return_t kr = task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, bp);
  if (kr || !MACH_PORT_VALID(*bp)) {
    printf("ct bootstrap=unavailable kr=%d ipc_reply=unproven\n", kr);
    return 10;
  }
  puts("ct bootstrap=present");
  return 0;
}
