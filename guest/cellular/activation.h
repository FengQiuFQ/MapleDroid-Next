// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <sys/stat.h>

#define IDROID_CT_NATIVE_ENABLED "/private/var/db/idroid/ct-native.enabled"
#define IDROID_CT_STATUS_ENABLED "/private/var/db/idroid/ct-status.enabled"

// A stale launchd cache must not turn a removed opt-in back into a publisher.
// Match fwprep's regular-file check; a directory or symlink is not consent.
static inline int idroid_ct_enabled(const char *marker) {
  struct stat info;
  return !lstat(marker, &info) && S_ISREG(info.st_mode);
}
