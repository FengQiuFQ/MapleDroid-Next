// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <string_view>

namespace idroid::panel {
// --only matches a basename. Keep the two optional playback settings out
// of other executables' environments before either spawn or exec copies them.
inline int restrict_bili_profile(const char* path, const char** env, int count, bool phone,
                                 bool (*entitlement)(const char*, const char*, char*, size_t)) {
  constexpr std::string_view library = "DYLD_INSERT_LIBRARIES=/usr/libexec/idroid-bili-next.dylib";
  int mode = -1, adapter = -1;
  for (int i = 0; i < count; ++i) {
    std::string_view item(env[i]);
    if (item.starts_with("IDROID_BILI_VIDEO=")) mode = i;
    if (item == library) adapter = i;
  }
  if (mode < 0 && adapter < 0) return count;
  if (phone && mode >= 0 && adapter >= 0 && std::string_view(path).ends_with(".app/bili-universal")) {
    char id[96] = {};
    // The published app identifier and the one generated for its bundle
    // by guest/installer/idroid-installd.m when signing a local IPA.
    if (entitlement(path, "application-identifier", id, sizeof id) &&
        (std::string_view(id) == "746845GC96.tv.danmaku.bilianime" ||
         std::string_view(id) == "IDROIDAPPS.tv.danmaku.bilianime"))
      return count;
  }
  int kept = 0;
  for (int i = 0; i < count; ++i)
    if (i != mode && i != adapter) env[kept++] = env[i];
  return kept;
}
}  // namespace idroid::panel
