// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdlib>
#include <cstring>
#include <sys/un.h>

namespace idroid::bluetooth {
// Only the panel supplies this host environment entry, after it binds the socket.
// The guest sees the VIRT endpoints, never the Android socket name.
inline const char* panel_name() {
  const char* name = getenv("IDROID_BT_SOCKET");
  return name && *name && strlen(name) < sizeof(sockaddr_un::sun_path) ? name : nullptr;
}
inline bool enabled() { return panel_name() != nullptr; }
void closing(int fd);
int open_endpoint(const char* path);
}  // namespace idroid::bluetooth
