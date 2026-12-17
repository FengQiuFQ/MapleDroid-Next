// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "../../guest/cellular/activation.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void) {
  char root[] = "/tmp/idroid-ct-activation-XXXXXX";
  assert(mkdtemp(root));
  char marker[128], alias[128];
  snprintf(marker, sizeof marker, "%s/marker", root);
  snprintf(alias, sizeof alias, "%s/alias", root);
  assert(!idroid_ct_enabled(marker));
  assert(!mkdir(marker, 0700));
  assert(!idroid_ct_enabled(marker));
  assert(!rmdir(marker));
  int fd = open(marker, O_WRONLY | O_CREAT | O_EXCL, 0600);
  assert(fd >= 0 && !close(fd));
  assert(idroid_ct_enabled(marker));
  assert(!symlink(marker, alias));
  assert(!idroid_ct_enabled(alias));
  assert(!unlink(marker));
  assert(!idroid_ct_enabled(marker) && !idroid_ct_enabled(alias));
  assert(!unlink(alias) && !rmdir(root));
  puts("ctactivation missing_directory_symlink_revocation=accepted");
  return 0;
}
