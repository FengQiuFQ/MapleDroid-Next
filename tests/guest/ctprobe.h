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
  // Report the timeout only by exit status. Even a short write can block on a full pipe.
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
  // MACH_PORT_VALID only excludes sentinel names. The right can already
  // have died. A send right alone still says nothing about its server.
  mach_port_type_t type = 0;
  kr = mach_port_type(mach_task_self(), *bp, &type);
  if (kr || !(type & MACH_PORT_TYPE_SEND)) {
    mach_port_deallocate(mach_task_self(), *bp);
    *bp = MACH_PORT_NULL;
    printf("ct bootstrap=unconfirmed type_kr=%d ipc_reply=unproven\n", kr);
    return 10;
  }
  puts("ct bootstrap=present");
  return 0;
}
