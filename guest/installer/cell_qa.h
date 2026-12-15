// SPDX-License-Identifier: GPL-3.0-or-later
// QA only. Run fixed, separately signed probes as children of the booted
// installer. No command strings, environment, service registration or UI.
#pragma once
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

static int cellProbe(char *path, char *mode) {
  char *args[] = {path, mode, NULL};
  char *env[] = {NULL};
  posix_spawnattr_t attr;
  posix_spawn_file_actions_t files;
  if (posix_spawnattr_init(&attr)) return -1;
  int err = posix_spawn_file_actions_init(&files);
  pid_t pid = 0;
  if (!err) {
    // Only retain exit classifications, never framework output.
    err = posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT);
    for (int i = 0; !err && i < 3; ++i)
      err = posix_spawn_file_actions_addopen(&files, i, "/dev/null", O_RDWR, 0);
    if (!err) err = posix_spawn(&pid, path, &files, &attr, args, env);
    posix_spawn_file_actions_destroy(&files);
  }
  posix_spawnattr_destroy(&attr);
  if (err || pid <= 0) return -1;

  // Include loader stalls before the probe's own five-second alarm.
  int status;
  for (int i = 0; i < 120; ++i) {
    pid_t done = waitpid(pid, &status, WNOHANG);
    if (done == pid) return WIFEXITED(status) ? WEXITSTATUS(status) : -2;
    if (done < 0 && errno != EINTR) return -3;
    usleep(50000);
  }
  if (kill(pid, SIGKILL) && errno != ESRCH) return -3;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
  return -4;
}

// The standalone test and the opt-in installer use the same signed binaries.
#if IDROID_CELL_QA
#define CT_TEST_BIN "/usr/libexec/idroid-"
#else
#define CT_TEST_BIN "/usr/local/bin/idroid-"
#endif

static void cellRun(int fd) {
  // A lookup establishes visibility in this guest, not a live service reply.
  int before = cellProbe(CT_TEST_BIN "ctlookup", "lookup-ct");
  int active = -5, after = -5;
  if (before == 0) {
    active = cellProbe(CT_TEST_BIN "ctgetter", "active");
    after = cellProbe(CT_TEST_BIN "ctlookup", "lookup-ct");
  }
  dprintf(fd, "%d %d %d\n", before, active, after);
  close(fd);
}
