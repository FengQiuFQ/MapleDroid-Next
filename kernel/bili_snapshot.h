// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <sys/stat.h>
#include <unistd.h>

#include <cstring>

namespace idroid::panel {
// Process-local, populated only after the phone player and the sealed copy
// both passed validation. Do not resolve this name through guest symlinks.
inline constexpr char kBiliPath[] = "/usr/libexec/idroid-bili-next.dylib";
inline int bili_fd = -1;
inline char bili_host[64];

inline bool bili_snapshot_file(int fd) {
  struct stat a, b;
  return bili_fd >= 0 && !fstat(fd, &a) && !fstat(bili_fd, &b) &&
         a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

inline void reset_bili_snapshot() {
  if (bili_fd >= 0) close(bili_fd);
  bili_fd = -1;
  bili_host[0] = 0;
}
}  // namespace idroid::panel
