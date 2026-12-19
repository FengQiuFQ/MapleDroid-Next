// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef IDROID_REBOOT_REQUEST_H
#define IDROID_REBOOT_REQUEST_H
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

// Success acknowledges durable publication for this boot, not completion of
// the replacement boot. Android retains a claimed request until ending it.
static int rootlessRequestRestart(void) {
  int input = open("/private/var/idroid/boot-session", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (input < 0) return 1;
  char token[38];
  size_t count = 0;
  while (count < sizeof token) {
    ssize_t n = read(input, token + count, sizeof token - count);
    if (n < 0 && errno == EINTR) continue;
    if (n < 0) { close(input); return 1; }
    if (!n) break;
    count += (size_t)n;
  }
  struct stat st;
  int valid = !fstat(input, &st) && S_ISREG(st.st_mode) && count == 37 && token[36] == '\n';
  close(input);
  for (size_t i = 0; valid && i < 36; ++i)
    valid = (i == 8 || i == 13 || i == 18 || i == 23) ? token[i] == '-' :
        (token[i] >= '0' && token[i] <= '9') || (token[i] >= 'a' && token[i] <= 'f');
  if (!valid) return 1;
  char temporary[] = "/private/var/idroid/reboot-request.XXXXXX";
  int output = mkstemp(temporary);
  if (output < 0) return 1;
  size_t written = 0;
  while (written < count) {
    ssize_t n = write(output, token + written, count - written);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    written += (size_t)n;
  }
  int failed = written != count || fsync(output) != 0;
  if (close(output)) failed = 1;
  if (failed || rename(temporary, "/private/var/idroid/reboot-request")) {
    unlink(temporary);
    return 1;
  }
  return 0;
}
#endif
