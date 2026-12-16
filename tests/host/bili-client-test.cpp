// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../kernel/bili_client.h"
#include "../../kernel/path.h"

#include <fcntl.h>

#include <cassert>
#include <cstdio>
#include <string>

namespace {
constexpr auto program = "/private/var/containers/Bundle/Application/UUID/Bili.app/bili-universal";
constexpr auto official = "746845GC96.tv.danmaku.bilianime";
constexpr auto library = "DYLD_INSERT_LIBRARIES=/usr/libexec/idroid-bili-next.dylib";
constexpr auto mode = "IDROID_BILI_VIDEO=sample";
constexpr auto software = "IDROID_BILI_VIDEO=sample-software";
constexpr auto custom = "DYLD_INSERT_LIBRARIES=custom";

// Synthetic bytes only. Layouts from mach-o/fat.h, mach-o/loader.h and
// XNU osfmk/kern/cs_blobs.h (SuperBlob, CodeDirectory and XML entitlements).
void slice(int fd, const char* id, uint32_t subtype = 0) {
  std::string xml = id ? std::string("<key>application-identifier</key>\n<string>") + id + "</string>" : "";
  xml = "<plist><dict>" + xml + "</dict></plist>";
  uint32_t size = 28 + 24 + 8 + xml.size();
  auto be = [](uint32_t n) { return __builtin_bswap32(n); };
  uint32_t data[] = {
      0xfeedfacf, 0x0100000c, subtype, 2, 1, 16, 0, 0, 0x1d, 16, 48, size,
      be(0xfade0cc0), be(size), be(2), 0, be(28), be(5), be(52),
      be(0xfade0c02), be(24), 0, 0, 0, be(24), be(0xfade7171), be(8 + xml.size()),
  };
  assert(write(fd, data, sizeof data) == sizeof data);
  assert(write(fd, xml.data(), xml.size()) == static_cast<ssize_t>(xml.size()));
}

int image(char* name, const char* id) {
  int fd = mkstemp(name);
  assert(fd >= 0);
  slice(fd, id);
  return fd;
}

idroid::loader::Image mapped(int fd) {
  struct stat st;
  assert(fstat(fd, &st) == 0);
  idroid::loader::Image exe;
  exe.ino = st.st_ino;
  exe.host_dev = st.st_dev;
  exe.size = st.st_size;
  exe.ctime_sec = st.st_ctim.tv_sec;
  exe.ctime_nsec = st.st_ctim.tv_nsec;
  exe.slice_size = st.st_size;
  exe.has_entitlements_hash = idroid::trap::codesign_parse::entitlements_hash(fd, 0, exe.slice_size,
                                                                             exe.entitlements_hash);
  return exe;
}

namespace panel = idroid::panel;
std::string root;
// SHA-256 of "abc" (FIPS 180 example).
constexpr auto sample = "sample ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
constexpr auto soft = "sample-software ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

void check(int held, const idroid::loader::Image& exe, bool allowed, const char* path = program,
           bool phone = true, const char* selection = sample) {
  const char* env[] = {"A=1", "B=2", nullptr};
  std::vector<const char*> filtered;
  auto result = panel::bili_profile(selection, root.c_str(), path, env, phone, held, exe, filtered);
  assert((result != env) == allowed && (panel::bili_fd >= 0) == allowed);
  assert(result[0] == env[0] && result[1] == env[1]);
  if (allowed) {
    assert(!strcmp(result[2], !strcmp(selection, soft) ? software : mode));
    assert(!strcmp(result[3], library) && !result[4]);
  }
  panel::reset_bili_snapshot();
}

void check_file_limit(int fd, const idroid::loader::Image& exe) {
  struct rlimit saved;
  assert(getrlimit(RLIMIT_FSIZE, &saved) == 0);
  // Force the write-time failure deterministically, as if the limit changed
  // immediately after the size preflight. Use a fresh, empty memfd.
  const std::vector<uint8_t> bytes{'a', 'b', 'c'};
  assert(saved.rlim_cur >= bytes.size());
  int copy = static_cast<int>(syscall(SYS_memfd_create, "bili-limit", MFD_CLOEXEC));
  assert(copy >= 0);
  sigset_t set, original, current;
  sigemptyset(&set);
  sigaddset(&set, SIGXFSZ);
  assert(pthread_sigmask(SIG_UNBLOCK, &set, &original) == 0);
  auto small = saved;
  small.rlim_cur = 0;
  assert(setrlimit(RLIMIT_FSIZE, &small) == 0);
  check(fd, exe, false);
  assert(!panel::bili_write_snapshot(copy, bytes));
  assert(pthread_sigmask(SIG_BLOCK, &set, &current) == 0 && !sigismember(&current, SIGXFSZ));
  assert(sigpending(&current) == 0 && !sigismember(&current, SIGXFSZ));
  assert(raise(SIGXFSZ) == 0);
  assert(!panel::bili_write_snapshot(copy, bytes));
  assert(sigpending(&current) == 0 && sigismember(&current, SIGXFSZ) == 1);
  const timespec poll{};
  assert(sigtimedwait(&set, nullptr, &poll) == SIGXFSZ);
  assert(setrlimit(RLIMIT_FSIZE, &saved) == 0);
  assert(panel::bili_write_snapshot(copy, bytes));
  assert(pthread_sigmask(SIG_SETMASK, &original, &current) == 0 && sigismember(&current, SIGXFSZ) == 1);
  close(copy);
}
}  // namespace

int main() {
  const std::string entry = std::string("<key>application-identifier</key><string>") + official + "</string>";
  auto identity = [](const std::string& body) {
    const std::string xml = "<plist><dict>" + body + "</dict></plist>";
    return panel::bili_identity(reinterpret_cast<const uint8_t*>(xml.data()), xml.size());
  };
  assert(identity(entry));
  assert(!identity("<!--" + entry + "-->"));
  assert(!identity("<key>nested</key><dict>" + entry + "</dict>"));
  assert(!identity(entry + entry));
  const auto escaped = "<key>application&#45;identifier</key><string>other</string>";
  assert(!identity(escaped + entry));
  assert(!identity(entry + escaped));
  assert(!identity("<key>application-identifier</key><true/>"));
  char home[] = "/tmp/bili-panel-XXXXXX";
  assert(mkdtemp(home));
  root = std::string(home) + "/root";
  assert(mkdir(root.c_str(), 0700) == 0);
  std::string source = std::string(home) + "/idroid-bili-next.dylib";
  int staged = open(source.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
  assert(staged >= 0 && write(staged, "abc", 3) == 3);
  char path[] = "/tmp/bili-image-XXXXXX", other[] = "/tmp/bili-update-XXXXXX";
  int fd = image(path, official);
  auto exe = mapped(fd);
  // Leave the matching library in place. Only the profile changes.
  const char* modes[] = {nullptr, sample, soft, nullptr};
  for (const char* selection : modes) {
    check(fd, exe, selection != nullptr, program, true, selection);
    check(fd, exe, false, "/usr/libexec/videocodecd", true, selection);
  }
  check_file_limit(fd, exe);
  // With the same blob bytes, a non-entitlement slot must not qualify.
  uint32_t slot = __builtin_bswap32(4u);
  assert(pwrite(fd, &slot, sizeof slot, 48 + 20) == sizeof slot);
  check(fd, mapped(fd), false);
  slot = __builtin_bswap32(5u);
  assert(pwrite(fd, &slot, sizeof slot, 48 + 20) == sizeof slot);
  exe = mapped(fd);
  check(fd, exe, true);
  check(fd, exe, false, program, true, "IDROID_BILI_VIDEO=unknown");
  check(fd, exe, false, program, false);
  check(fd, exe, false, "/usr/bin/bili-universal");
  check(fd, exe, false, "/App.app/PlugIns/Bili.appex/bili-universal");
  check(-1, exe, false);
  auto mismatch = exe;
  ++mismatch.host_dev;
  check(fd, mismatch, false);
  mismatch = exe;
  mismatch.slice_offset = 4096;
  check(fd, mismatch, false);

  // The phone maps the first arm64 slice. The generic reader prefers arm64e.
  char dual[] = "/tmp/bili-fat-XXXXXX";
  int fat = mkstemp(dual);
  assert(fat >= 0 && unlink(dual) == 0);
  uint32_t header[] = {0xcafebabe, 2, 0x0100000c, 0, 4096, 4096, 12,
                       0x0100000c, 2, 8192, 4096, 12};
  for (auto& word : header) word = __builtin_bswap32(word);
  assert(write(fat, header, sizeof header) == sizeof header);
  assert(lseek(fat, 4096, SEEK_SET) == 4096);
  slice(fat, official);
  assert(lseek(fat, 8192, SEEK_SET) == 8192);
  slice(fat, "IDROIDAPPS.org.example.Other", 2);
  assert(ftruncate(fat, 12288) == 0);
  auto first = mapped(fat);
  first.slice_offset = first.slice_size = 4096;
  first.has_entitlements_hash = idroid::trap::codesign_parse::entitlements_hash(fat, 4096, 4096,
                                                                               first.entitlements_hash);
  check(fat, first, true);
  auto second = first;
  second.slice_offset = 8192;
  check(fat, second, false);
  first.slice_size = 48;
  check(fat, first, false);  // signature outside the mapped extent
  namespace cp = idroid::trap::codesign_parse;
  cp::ParsedSig sig{};
  assert(cp::parse_macho_signature(fat, &sig) && sig.slice_offset == second.slice_offset);
  cp::free_parsed_sig(&sig);
  close(fat);

  // The same pathname now resolves to a different inode. Neither the
  // outgoing identity nor a newly opened unrelated image may authorize it.
  int replacement = image(other, "OTHERTEAM1.tv.danmaku.bilianime");
  assert(rename(other, path) == 0);
  int current = open(path, O_RDONLY);
  assert(current >= 0 && mapped(current).ino == mapped(replacement).ino);
  check(fd, mapped(current), false);
  check(current, mapped(current), false);
  check(current, exe, false);
  // A replacement can also change the held file's ctime. Use the new
  // metadata here to isolate the separate same-inode test below.
  exe = mapped(fd);
  check(fd, exe, true);
  assert(pwrite(fd, "a", 1, 8) == 1);
  auto before = exe;
  exe = mapped(fd);
  // A coarse timestamp filesystem can place both writes in the same tick.
  if (before.ctime_sec == exe.ctime_sec && before.ctime_nsec == exe.ctime_nsec) --before.ctime_sec;
  check(fd, before, false);
  auto wrong_identity = exe;
  wrong_identity.entitlements_hash[0] ^= 1;  // same size, inode and coarse change time
  check(fd, wrong_identity, false);
  check(fd, exe, true);
  close(current);
  close(replacement);
  assert(unlink(path) == 0);

  const char* inherited[] = {custom, mode, library, nullptr};
  const char* duplicates[] = {software, mode, library, library, nullptr};
  const char* incomplete[] = {library, nullptr};
  const char* off[] = {custom, nullptr};
  for (auto env : {inherited, duplicates, incomplete, off}) {
    for (const char* setting : {static_cast<const char*>(nullptr), sample}) {
      std::vector<const char*> filtered;
      assert(panel::bili_profile(setting, root.c_str(), program, env, true, fd, exe, filtered) == env);
      assert(panel::bili_fd < 0);
    }
  }
  const char* clean[] = {"A=1", nullptr};
  std::vector<const char*> active, next;
  auto result = panel::bili_profile(sample, root.c_str(), program, clean, true, fd, exe, active);
  assert(result != clean && panel::bili_fd >= idroid::fileport::kPrivate);
  assert(pwrite(staged, "bad", 3, 0) == 3);
  assert(pwrite(panel::bili_fd, "bad", 3, 0) < 0 && ftruncate(panel::bili_fd, 0) < 0);
  // A guest-side replacement at the install name must never win a later lookup.
  idroid::path::set_root(root.c_str());
  assert(symlink("/unrelated", (root + "/usr").c_str()) == 0);
  char resolved[idroid::path::kMax];
  assert(idroid::path::resolve(panel::kBiliPath, true, resolved) == 0);
  assert(panel::bili_snapshot_path(resolved));
  int reader = open(resolved, O_RDONLY);
  char bytes[3];
  assert(reader >= 0 && panel::bili_snapshot_file(reader) && !panel::bili_snapshot_file(staged));
  assert(read(reader, bytes, 3) == 3 && !memcmp(bytes, "abc", 3));
  close(reader);
  char old_mode[] = "IDROID_BILI_VIDEO=sample";
  char old_lib[] = "DYLD_INSERT_LIBRARIES=/usr/libexec/idroid-bili-next.dylib";
  panel::bili_mode_addr = reinterpret_cast<uint64_t>(old_mode);
  panel::bili_library_addr = reinterpret_cast<uint64_t>(old_lib);
  assert(panel::bili_inherited(reinterpret_cast<uint64_t>(old_mode)));
  assert(panel::bili_inherited(reinterpret_cast<uint64_t>(old_lib)));
  assert(!panel::bili_inherited(reinterpret_cast<uint64_t>(mode)));
  assert(!panel::bili_inherited(reinterpret_cast<uint64_t>(library)));
  old_mode[0] = 'X';
  assert(!panel::bili_inherited(reinterpret_cast<uint64_t>(old_mode)));
  const char* caller[] = {mode, nullptr};
  result = panel::bili_profile(sample, root.c_str(), "/bin/other", caller, true, fd, exe, next);
  assert(result == caller && panel::bili_fd < 0);
  assert(idroid::path::resolve(panel::kBiliPath, true, resolved) == 0);
  assert(!panel::bili_snapshot_path(resolved));
  assert(std::string(resolved) == root + "/unrelated/libexec/idroid-bili-next.dylib");
  assert(unlink((root + "/usr").c_str()) == 0);
  check(fd, exe, false);  // staged copy changed since boot
  assert(pwrite(staged, "abc", 3, 0) == 3);
  close(staged);
  std::string moved = source + ".old";
  assert(rename(source.c_str(), moved.c_str()) == 0);
  assert(symlink(moved.c_str(), source.c_str()) == 0);
  check(fd, exe, false);
  assert(unlink(source.c_str()) == 0 && rename(moved.c_str(), source.c_str()) == 0);
  close(fd);
  const char* ids[] = {nullptr, "IDROIDAPPS.tv.danmaku.bilianime",
                       "746845GC96.tv.danmaku.bilianime.extra", "IDROIDAPPS.org.example.Other"};
  for (auto id : ids) {
    char name[] = "/tmp/bili-signer-XXXXXX";
    fd = image(name, id);
    assert(unlink(name) == 0);
    check(fd, mapped(fd), id == ids[1]);
    close(fd);
  }
  assert(unlink(source.c_str()) == 0 && rmdir(root.c_str()) == 0 && rmdir(home) == 0);
  puts("Playback profile: slice, identity, developer environment, replacement and sealed snapshot passed");
}
