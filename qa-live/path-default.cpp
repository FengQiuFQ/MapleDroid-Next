// SPDX-License-Identifier: GPL-3.0-or-later
// Actions only: real upstream path.cpp/darwin.cpp and synthetic temporary files.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../../kernel/path.h"
#include "../../kernel/darwin.h"
namespace idroid {
uint32_t g_log_mask;
void logf(const char*, ...) {}
[[noreturn]] void fatal(const char*, ...) { std::abort(); }
}
int main() {
  using namespace idroid;
  char root[] = "/tmp/engfeyn-path.XXXXXX";
  if (!mkdtemp(root)) return 2;
  std::string dir = std::string(root) + "/dir", file = dir + "/file", link = dir + "/link";
  if (mkdir(dir.c_str(),0700)) return 2;
  int fd = open(file.c_str(),O_CREAT|O_WRONLY|O_EXCL,0600);
  if (fd < 0) return 2;
  close(fd);
  if (symlink("file",link.c_str())) return 2;
  path::set_root(root);
  // Use the unsealed/iOS policy selected for an ordinary iOS root by main.
  darwin::g_macos_ssv = false;
  int good = 0, bad = 0;
  auto check = [&](const char* name, bool follow, bool want) {
    char hp[path::kMax]; struct stat st{}; bool have = true;
    const int error = path::resolve_stat(name,follow,hp,&st,&have);
    const bool ok = error == 0 && have == want;
    std::printf("metadata_default case=%d error=%d have=%d expected=%d ok=%d\n",good+bad+1,error,have,want,ok);
    if (ok) ++good; else ++bad;
  };
  check("/dir/file",true,true);
  check("/dir",true,true);
  check("/dir/link",true,true);
  check("/dir/missing",true,false);
  check("/",true,false);
  check("/dir/.",true,false);
  check("/dir/link",false,false);
  check("/dev/null",true,false);
  unlink(link.c_str()); unlink(file.c_str()); rmdir(dir.c_str()); rmdir(root);
  std::printf("metadata_default summary passed=%d failed=%d\n",good,bad);
  return bad ? 1 : 0;
}
