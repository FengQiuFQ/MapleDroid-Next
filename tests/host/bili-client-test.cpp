// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../kernel/bili_client.h"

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
  exe.slice_size = st.st_size;
  return exe;
}

void check(int held, const idroid::loader::Image& exe, bool allowed, const char* path = program,
           bool phone = true, const char* selection = mode) {
  const char* env[] = {"A=1", selection, "B=2", library, nullptr};
  std::vector<const char*> filtered;
  auto result = idroid::panel::restrict_bili_profile(path, env, phone, held, exe, filtered);
  assert((result == env) == allowed);
  assert(result[0] == env[0] && result[allowed ? 2 : 1] == env[2] && !result[allowed ? 4 : 2]);
}
}  // namespace

int main() {
  char path[] = "/tmp/bili-image-XXXXXX", other[] = "/tmp/bili-update-XXXXXX";
  int fd = image(path, official);
  auto exe = mapped(fd);
  check(fd, exe, true);
  check(fd, exe, true, program, true, software);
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
  check(fd, exe, true);  // mapped before rename
  close(current);
  close(replacement);
  assert(unlink(path) == 0);

  const char* inherited[] = {custom, mode, library, nullptr};
  const char* duplicates[] = {software, mode, library, library, nullptr};
  const char* incomplete[] = {library, nullptr};
  const char* off[] = {custom, nullptr};
  for (auto env : {inherited, duplicates, incomplete, off}) {
    std::vector<const char*> filtered;
    auto result = idroid::panel::restrict_bili_profile(program, env, true, fd, exe, filtered);
    if (env == inherited || env == off) assert(result[0] == custom && !result[1]);
    else assert(!result[0]);
  }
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
  puts("Playback profile: mapped file, replaced path, slice, identity and environment passed");
}
