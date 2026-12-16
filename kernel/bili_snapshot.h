// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstring>

namespace idroid::panel {
// Process-local, populated only after the phone player and the sealed copy
// both passed validation. Do not resolve this name through guest symlinks.
inline constexpr char kBiliPath[] = "/usr/libexec/idroid-bili-next.dylib";
inline int bili_fd = -1;
inline char bili_host[64];
inline uint64_t bili_mode_addr = 0, bili_library_addr = 0;
inline constexpr char kBiliLibrary[] = "DYLD_INSERT_LIBRARIES=/usr/libexec/idroid-bili-next.dylib";

inline bool bili_inherited(uint64_t addr) {
  if (bili_fd < 0 || !addr) return false;
  const auto* value = reinterpret_cast<const char*>(addr);
  return (addr == bili_library_addr && !strcmp(value, kBiliLibrary)) ||
         (addr == bili_mode_addr && (!strcmp(value, "IDROID_BILI_VIDEO=sample") ||
                                     !strcmp(value, "IDROID_BILI_VIDEO=sample-software")));
}

inline bool bili_snapshot_path(const char* host) {
  return bili_fd >= 0 && !strcmp(host, bili_host);
}

inline bool bili_snapshot_file(int fd) {
  struct stat a, b;
  return bili_fd >= 0 && !fstat(fd, &a) && !fstat(bili_fd, &b) &&
         a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

inline void reset_bili_snapshot() {
  if (bili_fd >= 0) close(bili_fd);
  bili_fd = -1;
  bili_mode_addr = bili_library_addr = 0;
  bili_host[0] = 0;
}
}  // namespace idroid::panel
