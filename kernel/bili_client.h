// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <fcntl.h>
#include <linux/memfd.h>
#include <sys/stat.h>
#include <sys/syscall.h>

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "bili_snapshot.h"
#include "codesign_parse.h"
#include "fileport.h"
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
  if (cp::parse_macho_signature_at(fd, &sig, exe.slice_offset, exe.slice_size) && sig.ents_len > 8) {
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

// Read outside the guest root. Hash the private copy that will be sealed,
// never the pathname that the panel checked on an earlier boot step.
inline bool bili_snapshot(const char* root, std::string_view digest) {
  if (bili_fd >= 0 || digest.size() != 64) return false;
  std::string src = std::string(root) + "/../idroid-bili-next.dylib";
  int fd = open(src.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return false;
  struct stat st;
  std::vector<uint8_t> bytes;
  if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == getuid() &&
      st.st_nlink == 1 && st.st_size > 0 && st.st_size <= 1024 * 1024) {
    bytes.resize(st.st_size);
    if (pread(fd, bytes.data(), bytes.size(), 0) != st.st_size) bytes.clear();
  }
  close(fd);
  if (bytes.empty()) return false;
  uint8_t hash[32];
  trap::codesign_parse::sha256(bytes.data(), bytes.size(), hash);
  constexpr char hex[] = "0123456789abcdef";
  for (size_t i = 0; i < sizeof hash; ++i)
    if (hex[hash[i] >> 4] != digest[2 * i] || hex[hash[i] & 15] != digest[2 * i + 1]) return false;

  fd = static_cast<int>(syscall(SYS_memfd_create, "idroid-bili", MFD_CLOEXEC | MFD_ALLOW_SEALING));
  if (fd < 0) return false;
  constexpr int seals = F_SEAL_SEAL | F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_WRITE;
  if (pwrite(fd, bytes.data(), bytes.size(), 0) == static_cast<ssize_t>(bytes.size()) &&
      fcntl(fd, F_ADD_SEALS, seals) == 0)
    bili_fd = fcntl(fd, F_DUPFD_CLOEXEC, fileport::kPrivate);
  close(fd);
  if (bili_fd < 0) return false;
  snprintf(bili_host, sizeof bili_host, "/proc/self/fd/%d", bili_fd);
  int probe = open(bili_host, O_RDONLY | O_CLOEXEC);
  bool ok = probe >= 0 && bili_snapshot_file(probe);
  if (probe >= 0) close(probe);
  if (!ok) reset_bili_snapshot();
  return ok;
}

// Only the panel's private boot setting opts in. Developer --only, --guest-env
// and --system-env never enable this check or get rewritten by it.
inline const char* const* bili_profile(const char* profile, const char* root, const char* path,
                                       const char* const* env, bool phone, int fd,
                                       const loader::Image& exe, std::vector<const char*>& out) {
  constexpr std::string_view library = "DYLD_INSERT_LIBRARIES=/usr/libexec/idroid-bili-next.dylib";
  const bool inherited = bili_fd >= 0;
  reset_bili_snapshot();
  if (!profile || !phone) return env;
  if (!inherited && !std::string_view(path).ends_with(".app/bili-universal")) return env;
  bool conflict = false;
  for (auto p = env; p && *p; ++p) {
    std::string_view item(*p);
    if (inherited && (item == library || item == "IDROID_BILI_VIDEO=sample" ||
                      item == "IDROID_BILI_VIDEO=sample-software")) continue;
    if (item.starts_with("IDROID_BILI_VIDEO=") || item.starts_with("DYLD_INSERT_LIBRARIES="))
      conflict = true;
    out.push_back(*p);
  }
  std::string_view spec(profile);
  if (!conflict && std::string_view(path).ends_with(".app/bili-universal") &&
      (spec.starts_with("sample ") || spec.starts_with("sample-software ")) &&
      bili_image(fd, exe) && bili_snapshot(root, spec.substr(spec.find(' ') + 1))) {
    out.push_back(spec.starts_with("sample ") ? "IDROID_BILI_VIDEO=sample" : "IDROID_BILI_VIDEO=sample-software");
    out.push_back(library.data());
  } else if (!inherited) {
    return env;
  }
  out.push_back(nullptr);
  return out.data();
}
}  // namespace idroid::panel
