// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <sys/stat.h>

#include <string_view>
#include <vector>

#include "codesign_parse.h"
#include "loader.h"

namespace idroid::panel {
// A reinstall can replace the bundle between hold_image and map_executable.
// Use only the held descriptor, never a path lookup or the previous process.
inline bool bili_image(int fd, const loader::Image& exe) {
  struct stat st;
  if (fd < 0 || fstat(fd, &st) || st.st_dev != exe.host_dev || st.st_ino != exe.ino) return false;
  namespace cp = trap::codesign_parse;
  cp::ParsedSig sig{};
  bool allowed = false;
  // The generic signature reader can prefer a different slice in a fat binary.
  if (cp::parse_macho_signature(fd, &sig) && sig.slice_offset == exe.slice_offset && sig.ents_len > 8) {
    std::string_view xml(reinterpret_cast<const char*>(sig.ents + 8), sig.ents_len - 8);
    constexpr std::string_view key = "<key>application-identifier</key>";
    const size_t pos = xml.find(key);
    if (pos != xml.npos) {
      xml.remove_prefix(pos + key.size());
      const size_t start = xml.find_first_not_of(" \t\r\n");
      if (start != xml.npos) xml.remove_prefix(start);
      // Published identifier and the local IPA signer's identifier, respectively.
      allowed = xml.find(key) == xml.npos &&
                (xml.starts_with("<string>746845GC96.tv.danmaku.bilianime</string>") ||
                 xml.starts_with("<string>IDROIDAPPS.tv.danmaku.bilianime</string>"));
    }
  }
  cp::free_parsed_sig(&sig);
  return allowed;
}

// --only matches a basename. An inherited mode, competing loader or a
// mismatched process must not receive the panel's playback override.
inline const char* const* restrict_bili_profile(const char* path, const char* const* env, bool phone,
                                               int fd, const loader::Image& exe,
                                               std::vector<const char*>& filtered) {
  constexpr std::string_view library = "DYLD_INSERT_LIBRARIES=/usr/libexec/idroid-bili-next.dylib";
  int modes = 0, adapters = 0;
  bool valid = true;
  for (auto p = env; p && *p; ++p) {
    std::string_view item(*p);
    if (item.starts_with("IDROID_BILI_VIDEO=")) {
      ++modes;
      if (item != "IDROID_BILI_VIDEO=sample" && item != "IDROID_BILI_VIDEO=sample-software") valid = false;
    } else if (item == library) {
      ++adapters;
    } else if (item.starts_with("DYLD_INSERT_LIBRARIES=")) {
      valid = false;
    }
  }
  if (!modes && !adapters) return env;
  if (phone && valid && modes == 1 && adapters == 1 &&
      std::string_view(path).ends_with(".app/bili-universal") && bili_image(fd, exe)) return env;
  for (auto p = env; *p; ++p) {
    std::string_view item(*p);
    if (!item.starts_with("IDROID_BILI_VIDEO=") && item != library) filtered.push_back(*p);
  }
  filtered.push_back(nullptr);
  return filtered.data();
}
}  // namespace idroid::panel
