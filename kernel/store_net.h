// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <sys/stat.h>

#include <cstddef>
#include <string_view>

namespace idroid::store_net {

// Never make a socket result wait for a reader of a diagnostic pipe.
inline bool regular_log(int fd) {
  struct stat st;
  return fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
}

// Only the two app executables, including their container installations.
inline int role(std::string_view exe) {
  int app = 0;
  if (exe.ends_with("/AppStore.app/AppStore")) {
    app = 1;
    exe.remove_suffix(sizeof("/AppStore.app/AppStore") - 1);
  } else if (exe.ends_with("/Music.app/Music")) {
    app = 2;
    exe.remove_suffix(sizeof("/Music.app/Music") - 1);
  } else {
    return 0;
  }
  if (exe == "/Applications") return app;
  if (exe.starts_with("/private/")) exe.remove_prefix(8);
  constexpr std::string_view prefix = "/var/containers/Bundle/Application/";
  if (!exe.starts_with(prefix)) return 0;
  exe.remove_prefix(prefix.size());
  if (exe.size() != 36) return 0;
  for (size_t i = 0; i < exe.size(); ++i) {
    bool dash = i == 8 || i == 13 || i == 18 || i == 23;
    if (dash ? exe[i] != '-' : std::string_view("0123456789abcdefABCDEF").find(exe[i]) == exe.npos) return 0;
  }
  return app;
}

// Connection observations use Darwin errno values, independent of NSError.
inline bool connection_error(int code) {
  return (code >= 49 && code <= 54) || code == 60 || code == 61 || code == 64 || code == 65;
}

// Reading the host option consumes it even for an empty or failed copyout.
inline int option_code(int code, size_t capacity, int copy_error) {
  if (copy_error || capacity < sizeof(int)) return -2;
  return !code || connection_error(code) ? code : -1;
}

}  // namespace idroid::store_net
