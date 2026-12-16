// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <fcntl.h>
#include <linux/memfd.h>
#include <pthread.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>

#include <cerrno>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "../guest/installer/adhoc_sign.h"
#include "bili_snapshot.h"
#include "codesign_parse.h"
#include "fileport.h"
#include "loader.h"

namespace idroid::panel {
// Use the installer's bounded plist reader. A nested key or a comment
// does not describe the application. Skip ambiguous duplicate declarations.
inline bool bili_identity(const uint8_t* xml, size_t size) {
  constexpr auto key = "application-identifier";
  AdhocPlistVal* dict = nullptr;
  if (!adhoc_plist_parse_xml_checked(xml, size, &dict, true)) return false;
  const auto* value = adhoc_plist_dict_find(dict, key);
  bool allowed = value && value->kind == ADHOC_PLIST_STRING &&
                 (!strcmp(value->u.s, "746845GC96.tv.danmaku.bilianime") ||
                  !strcmp(value->u.s, "IDROIDAPPS.tv.danmaku.bilianime"));
  adhoc_plist_free(dict);
  return allowed;
}

// A reinstall can replace the bundle between hold_image and map_executable.
// Reject both replacement and an observed in-place change during identity reads.
inline bool bili_image(int fd, const loader::Image& exe) {
  auto unchanged = [&]() {
    struct stat st;
    return fd >= 0 && !fstat(fd, &st) && st.st_dev == exe.host_dev && st.st_ino == exe.ino &&
           st.st_size == exe.size && st.st_ctim.tv_sec == exe.ctime_sec && st.st_ctim.tv_nsec == exe.ctime_nsec;
  };
  if (!exe.has_entitlements_hash || !unchanged()) return false;
  namespace cp = trap::codesign_parse;
  cp::ParsedSig sig{};
  bool allowed = false;
  if (cp::parse_macho_signature_at(fd, &sig, exe.slice_offset, exe.slice_size) && sig.ents_len > 8) {
    uint8_t digest[32];
    cp::sha256(sig.ents, sig.ents_len, digest);
    allowed = !memcmp(exe.entitlements_hash, digest, sizeof digest) &&
              bili_identity(sig.ents + 8, sig.ents_len - 8) && unchanged();
  }
  cp::free_parsed_sig(&sig);
  return allowed;
}

// A sibling can lower RLIMIT_FSIZE after the preflight. Block SIGXFSZ only
// on this writer and leave any signal already pending for the caller alone.
inline bool bili_write_snapshot(int fd, const std::vector<uint8_t>& bytes) {
  sigset_t block, saved, pending;
  sigemptyset(&block);
  sigaddset(&block, SIGXFSZ);
  if (pthread_sigmask(SIG_BLOCK, &block, &saved) != 0) return false;
  bool ok = false;
  if (sigpending(&pending) == 0 && sigismember(&pending, SIGXFSZ) == 0) {
    ssize_t n = pwrite(fd, bytes.data(), bytes.size(), 0);
    ok = n == static_cast<ssize_t>(bytes.size());
    if (n < 0 && errno == EFBIG) {
      // An ignored signal may never be queued. Never wait for it.
      const timespec poll{};
      while (sigtimedwait(&block, nullptr, &poll) < 0 && errno == EINTR) {}
    }
  }
  return pthread_sigmask(SIG_SETMASK, &saved, nullptr) == 0 && ok;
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

  // Avoid SIGXFSZ if the launching process has lowered its file limit.
  struct rlimit limit;
  if (getrlimit(RLIMIT_FSIZE, &limit) != 0 || bytes.size() > limit.rlim_cur) return false;
  fd = static_cast<int>(syscall(SYS_memfd_create, "idroid-bili", MFD_CLOEXEC | MFD_ALLOW_SEALING));
  if (fd < 0) return false;
  constexpr int seals = F_SEAL_SEAL | F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_WRITE;
  if (bili_write_snapshot(fd, bytes) && fcntl(fd, F_ADD_SEALS, seals) == 0)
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
  reset_bili_snapshot();
  if (!profile || !phone || !std::string_view(path).ends_with(".app/bili-universal")) return env;
  for (auto p = env; p && *p; ++p) {
    std::string_view item(*p);
    if (item.starts_with("IDROID_BILI_VIDEO=") || item.starts_with("DYLD_INSERT_LIBRARIES=")) return env;
  }
  std::string_view spec(profile);
  if ((!spec.starts_with("sample ") && !spec.starts_with("sample-software ")) ||
      !bili_image(fd, exe) || !bili_snapshot(root, spec.substr(spec.find(' ') + 1))) return env;
  for (auto p = env; p && *p; ++p) out.push_back(*p);
  out.push_back(spec.starts_with("sample ") ? "IDROID_BILI_VIDEO=sample" : "IDROID_BILI_VIDEO=sample-software");
  out.push_back(kBiliLibrary);
  out.push_back(nullptr);
  return out.data();
}
}  // namespace idroid::panel
