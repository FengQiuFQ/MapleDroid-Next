// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of canonical executable path storage in the process table (proc::record_exec_image,
// proc::path_of, proc::image_of, proc::info_of_pid): symlinks such as /var -> private/var and
// relative paths must resolve to the same canonical guest path that dyld receives.
//   scripts/test-host.sh
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "../../kernel/path.h"
#include "../../kernel/proc.h"
#include "../../kernel/sensors.h"
#include "../../kernel/shm.h"

namespace idroid::trap {
static int lookups;
static bool entitled;
static bool replace_during_lookup;
bool entitlement(const char* path, const char* key, char*, size_t) {
  ++lookups;
  const bool result = entitled && !strcmp(key, sensors::kReaderEntitlement) && !strcmp(path, g_exe_path);
  if (replace_during_lookup) {
    // Publish a same-path exec before the old lookup can return its result.
    replace_during_lookup = false;
    entitled = !entitled;
    char host[idroid::path::kMax];
    int fd = proc::record_exec_image(path, host);
    if (fd < 0) abort();
    close(fd);
  }
  return result;
}
}  // namespace idroid::trap

namespace idroid {
char g_exe_path[path::kMax];
uint32_t g_log_mask = 0;
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
}
[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  abort();
}
}  // namespace idroid

using namespace idroid;

static int failures = 0;

static void check_str(const char* what, const char* got, const char* want) {
  if (!got || strcmp(got, want) != 0) {
    printf("FAIL %s: got '%s', want '%s'\n", what, got ? got : "(null)", want);
    ++failures;
  } else {
    printf("ok   %s\n", what);
  }
}

static void check(const char* what, bool ok) {
  if (!ok) {
    printf("FAIL %s\n", what);
    ++failures;
  } else {
    printf("ok   %s\n", what);
  }
}

int main() {
  const char* tmp = getenv("TMPDIR");
  if (!tmp || !*tmp) tmp = access("/data/local/tmp", W_OK) == 0 ? "/data/local/tmp" : "/tmp";
  char root[path::kMax];
  snprintf(root, sizeof root, "%s/procpathtest.XXXXXX", tmp);
  if (!mkdtemp(root)) {
    perror("mkdtemp");
    return 2;
  }

  auto mk = [&](const char* rel) {
    std::string p = std::string(root) + rel;
    if (mkdir(p.c_str(), 0755) != 0) {
      perror(p.c_str());
      exit(2);
    }
  };
  mk("/private");
  mk("/private/var");
  mk("/private/var/containers");
  mk("/private/var/containers/Bundle");
  mk("/private/var/containers/Bundle/Application");
  mk("/private/var/containers/Bundle/Application/UUID-1");
  mk("/private/var/containers/Bundle/Application/UUID-1/Demo.app");
  mk("/usr");
  mk("/usr/bin");

  const std::string bin_host =
      std::string(root) + "/private/var/containers/Bundle/Application/UUID-1/Demo.app/Demo";
  int fd = open(bin_host.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0755);
  if (fd < 0 || write(fd, "bin", 3) != 3) {
    perror("create demo binary");
    return 2;
  }
  close(fd);

  const std::string var_link = std::string(root) + "/var";
  const std::string alias_link = std::string(root) + "/usr/bin/demo-alias";
  const std::string loop_a = std::string(root) + "/loop_a";
  const std::string loop_b = std::string(root) + "/loop_b";
  if (symlink("private/var", var_link.c_str()) != 0 ||
      symlink("/var/containers/Bundle/Application/UUID-1/Demo.app/Demo", alias_link.c_str()) != 0 ||
      symlink("loop_b", loop_a.c_str()) != 0 || symlink("loop_a", loop_b.c_str()) != 0) {
    perror("symlink");
    return 2;
  }

  struct rlimit rl{};
  bool have_private_fd = false;
  if (getrlimit(RLIMIT_NOFILE, &rl) == 0) {
    if (rl.rlim_cur <= 2048 && (rl.rlim_max == RLIM_INFINITY || rl.rlim_max > 2048)) {
      rl.rlim_cur = 4096;
      if (rl.rlim_max != RLIM_INFINITY && rl.rlim_cur > rl.rlim_max) rl.rlim_cur = rl.rlim_max;
      setrlimit(RLIMIT_NOFILE, &rl);
    }
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0)
      have_private_fd = (rl.rlim_cur == RLIM_INFINITY || rl.rlim_cur > 2048);
  }

  shm::init();
  path::set_root(root);
  proc::init_first(100);

  const char* want = "/private/var/containers/Bundle/Application/UUID-1/Demo.app/Demo";
  auto& canonical = g_exe_path;
  char host[path::kMax];
  auto record = [&](const char* name) {
    int image = proc::record_exec_image(name, host);
    if (image >= 0) close(image);
    return image >= 0;
  };
  char got_path[path::kMax] = {};
  char img_path[path::kMax] = {};
  proc::ExecImage img{};
  proc::Info info{};

  const char* inherited[] = {"HOME=/var/mobile/Containers/Data/Caller", nullptr, nullptr};
  check_str("caller fallback", proc::spawn_home("", inherited), "/var/mobile/Containers/Data/Caller");
  inherited[1] = "CFFIXED_USER_HOME=/private/var/mobile/Containers/Data/Configured";
  check_str("configured fixed home wins", proc::spawn_home("", inherited), inherited[1] + 18);
  check_str("explicit container wins", proc::spawn_home("/explicit", inherited), "/explicit");
  const char* configured[] = {"HOME=/var/root", "HOME=/private/var/containers/Data/Only", nullptr};
  check_str("configured home only", proc::spawn_home("", configured), configured[1] + 5);
  configured[1] = nullptr;
  check("no match preserves inheritance", !proc::spawn_home("", configured));

  // 1. /var symlink prefix resolves to /private/var (matching dyld executable_path and XNU vn_getpath).
  record("/var/containers/Bundle/Application/UUID-1/Demo.app/Demo");
  check_str("var symlink canonical_out", canonical, want);
  check("path_of after /var exec", proc::path_of(100, got_path, sizeof got_path));
  check_str("path_of returns /private/var", got_path, want);
  check("info_of_pid after /var exec", proc::info_of_pid(100, &info));
  check_str("comm after /var exec", info.comm, "Demo");
  check("image_of after /var exec", proc::image_of(100, img_path, sizeof img_path, &img));
  check_str("image_of path returns /private/var", img_path, want);
  check("image_of records executable inode", img.ino != 0);
  if (have_private_fd)
    check("image_of holds open executable fd", img.fd >= 0 && proc::is_image_fd(img.fd));

  trap::entitled = true;
  check("reader cached for this image", proc::location_reader() && proc::location_reader() && trap::lookups == 1);
  trap::entitled = false;
  check("same path exec invalidates allow", record(want) && !proc::location_reader() && trap::lookups == 2);
  trap::entitled = true;
  check("same path exec invalidates denial", record(want) && proc::location_reader() && trap::lookups == 3);
  for (bool old : {true, false}) {
    trap::entitled = old;
    trap::replace_during_lookup = true;
    int before = trap::lookups;
    check(old ? "discard late allow" : "discard late denial",
          record(want) && proc::location_reader() == !old && proc::location_reader() == !old &&
              trap::lookups == before + 2);
  }

  // 2. Chained symlink whose basename differs from target resolves both path and comm to target.
  canonical[0] = 0;
  record("/usr/bin/demo-alias");
  check_str("chained symlink canonical_out", canonical, want);
  check("path_of after alias exec", proc::path_of(100, got_path, sizeof got_path));
  check_str("path_of resolves alias target", got_path, want);
  check("info_of_pid after alias exec", proc::info_of_pid(100, &info));
  check_str("comm matches resolved target basename", info.comm, "Demo");

  check("no-follow rejects alias", !record("/.nofollow/usr/bin/demo-alias"));
  check("no-follow clears old image", proc::image_of(100, img_path, sizeof img_path, &img) && img.fd == -1);
  check("chdir before relative alias exec", path::chdir("/usr/bin") == 0);
  check("relative alias opens after chdir", record("demo-alias"));
  check_str("post-action executable identity", g_exe_path, want);

  // 3. Relative path with .. and . resolves against cwd to canonical absolute path.
  check("chdir into /var bundle dir", path::chdir("/var/containers/Bundle/Application/UUID-1/Demo.app") == 0);
  canonical[0] = 0;
  record("../Demo.app/./Demo");
  check_str("relative path canonical_out", canonical, want);
  check("path_of after relative exec", proc::path_of(100, got_path, sizeof got_path));
  check_str("path_of resolves relative path", got_path, want);

  // 4. Missing leaf under a symlinked prefix still canonicalizes the prefix and leaves no open image fd.
  record("/var/missing/tool");
  check_str("missing leaf canonicalizes prefix", canonical, "/private/var/missing/tool");
  check("image_of missing leaf", proc::image_of(100, img_path, sizeof img_path, &img));
  check_str("path_of missing leaf", img_path, "/private/var/missing/tool");
  check("missing leaf leaves no image fd", img.fd == -1 && img.ino == 0);

  // 5. Symlink loop (path::resolve error) falls back cleanly to the caller path without crashing.
  record("/loop_a");
  check_str("ELOOP fallback canonical_out", canonical, "/loop_a");
  check("path_of ELOOP fallback", proc::path_of(100, got_path, sizeof got_path));
  check_str("path_of preserves caller path on ELOOP", got_path, "/loop_a");

  // 6. Canonical expansion crossing the 512-byte boundary (/var -> /private/var) must not truncate.
  std::string long_rel = "/private/var";
  std::string long_dirs[10];
  for (int i = 0; i < 10; ++i) {
    char seg[64];
    snprintf(seg, sizeof seg, "/seg%d_0123456789abcdef0123456789abcdef0123456789", i);
    long_rel += seg;
    long_dirs[i] = long_rel;
    mk(long_rel.c_str());
  }
  const std::string long_leaf = "/long_exec_target_01234";
  const std::string long_want = long_rel + long_leaf;
  const std::string long_var = "/var" + long_want.substr(12);  // strip "/private/var"
  const std::string long_host = std::string(root) + long_want;
  fd = open(long_host.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0755);
  if (fd < 0 || write(fd, "bin", 3) != 3) {
    perror("create long binary");
    return 2;
  }
  close(fd);
  check("long /var path fits under 512 while canonical exceeds 512",
        long_var.size() < 512 && long_want.size() > 512);
  record(long_var.c_str());
  check_str("long path canonical_out untruncated", canonical, long_want.c_str());
  check("path_of long canonical path", proc::path_of(100, got_path, sizeof got_path));
  check_str("path_of long canonical path untruncated", got_path, long_want.c_str());
  check("image_of long canonical path", proc::image_of(100, img_path, sizeof img_path, &img));
  check_str("image_of long canonical path untruncated", img_path, long_want.c_str());
  check("image_of long canonical path records inode", img.ino != 0);

  // A short alias can expand beyond the old runtime buffer even on a 1 KiB input ABI.
  const std::string segment = "/" + std::string(180, 'x');
  std::string deep = long_rel;
  for (int i = 0; i < 3; ++i) {
    deep += segment;
    mk(deep.c_str());
  }
  std::string target = deep + "/Demo";
  const std::string short_link = std::string(root) + "/deep";
  check("prepare deep alias", symlink(target.c_str(), short_link.c_str()) == 0);
  check("link deep executable", link(bin_host.c_str(), (std::string(root) + target).c_str()) == 0);
  check("open through short alias", target.size() > 1024 && record("/deep"));
  check_str("runtime keeps full identity", g_exe_path, target.c_str());
  check("compare full process identity", proc::image_of(100, img_path, sizeof img_path, &img));
  check_str("process and runtime identities agree", img_path, g_exe_path);
  unlink(short_link.c_str());
  unlink((std::string(root) + target).c_str());
  for (int i = 0; i < 3; ++i) {
    rmdir((std::string(root) + deep).c_str());
    deep.resize(deep.size() - segment.size());
  }

  // Direct cleanup without shelling out through system().
  unlink(long_host.c_str());
  for (int i = 9; i >= 0; --i) rmdir((std::string(root) + long_dirs[i]).c_str());
  unlink(loop_b.c_str());
  unlink(loop_a.c_str());
  unlink(alias_link.c_str());
  unlink(var_link.c_str());
  unlink(bin_host.c_str());
  const char* dirs[] = {
      "/usr/bin",
      "/usr",
      "/private/var/containers/Bundle/Application/UUID-1/Demo.app",
      "/private/var/containers/Bundle/Application/UUID-1",
      "/private/var/containers/Bundle/Application",
      "/private/var/containers/Bundle",
      "/private/var/containers",
      "/private/var",
      "/private",
      "",
  };
  for (const char* rel : dirs) rmdir((std::string(root) + rel).c_str());

  printf(failures ? "FAILED\n" : "done\n");
  return failures != 0;
}
