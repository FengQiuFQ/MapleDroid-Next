// SPDX-License-Identifier: GPL-3.0-or-later
#define main exec_snapshot_fixture_main
#include "execinjecttest.cpp"
#undef main
#include <sys/xattr.h>

namespace idroid::path { int copy_jb_link(const char*, const char*); }
namespace {
const char* denied_attribute;
bool deny_mode;
}
extern "C" int __real_fsetxattr(int, const char*, const void*, size_t, int);
extern "C" int __wrap_fsetxattr(int fd, const char* name, const void* value, size_t size, int flags) {
  if (denied_attribute && !strcmp(name, denied_attribute)) { errno = EDEADLK; return -1; }
  return __real_fsetxattr(fd, name, value, size, flags);
}
extern "C" int __real_fchmod(int, mode_t);
extern "C" int __wrap_fchmod(int fd, mode_t mode) {
  if (deny_mode) { errno = EDEADLK; return -1; }
  return __real_fchmod(fd, mode);
}

int main() {
  char temp[] = "/tmp/rootlessmetadata.XXXXXX";
  if (!mkdtemp(temp)) return 2;
  const std::string root(temp), source = root + "/source", destination = root + "/copy";
  idroid::path::set_root(temp);
  int fd = open(source.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
  check(fd >= 0 && write(fd, "payload", 7) == 7, "create real metadata source");
  close(fd);
  check(idroid::darwin::set_owner(source.c_str(), -1, 501, 20) == 0 &&
        idroid::darwin::set_guest_mode(source.c_str(), -1, 04750) == 0,
        "record real guest owner and non-host mode");
  for (int mode = 0; mode != 3; ++mode) {
    denied_attribute = mode == 0 ? "user.idroid.owner" : mode == 2 ? "user.idroid.mode" : nullptr;
    deny_mode = mode == 1;
    const int e = idroid::path::copy_jb_link(source.c_str(), destination.c_str());
    check(e == (mode == 2 ? EIO : EDEADLK), "metadata restoration reports Linux error without double translation");
    check(access(destination.c_str(), F_OK) != 0, "failed metadata restoration must not publish a backup");
    for (const auto& entry : std::filesystem::directory_iterator(root))
      check(entry.path().filename().string().find(".idroid-link-") != 0, "failed copy removes its private staging file");
    unlink(destination.c_str());
  }
  deny_mode = false; denied_attribute = nullptr;
  check(idroid::path::copy_jb_link(source.c_str(), destination.c_str()) == 0, "retry publishes a complete backup");
  struct stat st{};
  check(stat(destination.c_str(), &st) == 0, "published backup exists");
  idroid::darwin::apply_guest_mode(st, destination.c_str(), -1, false);
  check(st.st_uid == 501 && st.st_gid == 20 && (st.st_mode & 07777) == 04750,
        "successful backup preserves actual guest owner and mode");
  std::filesystem::remove_all(root);
  return failures != 0;
}
