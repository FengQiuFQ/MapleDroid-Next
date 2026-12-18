// SPDX-License-Identifier: GPL-3.0-or-later
// Compile in Actions against a verbatim access/faccessat case extracted from
// kernel/bsd.cpp. Helpers are deterministic doubles; this is not guest execution.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>
namespace {
int denied, missing, disk, torch_node, sealed, metadata = 1, queries, last_mode;
bool last_effective;
struct Sys { int err; static Sys ok() { return {0}; } static Sys fail(int e) { return {e}; } };
enum { B_access, B_faccessat };
namespace d {
constexpr int EFAULT_=14, EACCES_=13, EROFS_=30, EPERM_=1, AT_EACCESS_=0x10;
bool is_macos_sealed_host_path(const char*) { return sealed; }
}
namespace path {
constexpr int kMax = 128;
int resolve(const char* name, bool, char* out) {
  if (!name) return 14;
  strcpy(out, torch_node ? "/torch" : "/synthetic");
  return missing;
}
int resolve_stat(const char* name, bool follow, char* out, struct stat*, bool* have) {
  int result = resolve(name, follow, out);
  *have = !result && metadata;
  return result;
}
}
namespace sandbox { bool host_path_denied(const char*, bool) { return denied; } }
namespace torch { constexpr const char* kDevice = "/torch"; }
const char* gstr(uint64_t p) { return reinterpret_cast<const char*>(p); }
int at_path(int64_t dirfd, uint64_t name, bool follow, char* out, struct stat* st=nullptr, bool* have=nullptr) {
  if (!name) return 14;
  if (gstr(name)[0] != '/' && dirfd == -1) return 9;
  if (st && have) return path::resolve_stat(gstr(name), follow, out, st, have);
  return path::resolve(gstr(name), follow, out);
}
bool disk_node(const char*, bool*, uint32_t*, void*) { return disk; }
int access_guest(const char*, int mode, bool effective) { ++queries; last_mode=mode; last_effective=effective; return 0; }
Sys call(int n, const uint64_t* a) {
  switch(n) {
#include "access-case.inc"
    default: return Sys::fail(22);
  }
}
int failures;
void check(bool ok, const char* text) { if(!ok) { std::printf("FAIL %s\n",text); ++failures; } }
void reset() { denied=missing=disk=torch_node=sealed=queries=0; metadata=1; last_effective=false; }
}
int main() {
  uint64_t a[4] = {reinterpret_cast<uint64_t>("/exists"), F_OK, 0, 0};
  reset(); check(!call(B_access,a).err && queries==!EXPECT_FAST,"eligible F_OK final query count");
  reset(); denied=1; check(call(B_access,a).err==1 && !queries,"sandbox denial precedes metadata shortcut");
  reset(); metadata=0; check(!call(B_access,a).err && queries==1,"missing metadata retains access query");
  reset(); missing=2; check(call(B_access,a).err==2 && !queries,"resolution error retained");
  reset(); a[0]=0; check(call(B_access,a).err==14,"null pathname is EFAULT"); a[0]=reinterpret_cast<uint64_t>("/exists");
  reset(); a[1]=R_OK; check(!call(B_access,a).err && queries==1 && last_mode==R_OK,"permission query unchanged");
  reset(); a[1]=W_OK; sealed=1; check(call(B_access,a).err==30 && !queries,"sealed write retained");
  reset(); a[1]=8; check(!call(B_access,a).err && queries==1,"non-exact mode is not shortcut");
  reset(); a[1]=F_OK; disk=1; check(!call(B_access,a).err && !queries,"disk special case retained");
  reset(); torch_node=1; a[1]=X_OK; check(call(B_access,a).err==13 && !queries,"torch executable denial retained");
  reset(); a[0]=static_cast<uint64_t>(-1); a[1]=reinterpret_cast<uint64_t>("/absolute"); a[2]=F_OK;
  check(!call(B_faccessat,a).err && queries==!EXPECT_FAST,"absolute faccessat ignores dirfd");
  reset(); a[1]=reinterpret_cast<uint64_t>("relative"); check(call(B_faccessat,a).err==9 && !queries,"relative invalid dirfd retained");
  reset(); a[0]=5; a[2]=R_OK; a[3]=d::AT_EACCESS_; check(!call(B_faccessat,a).err && queries==1 && last_effective,"effective ID path retained");
  std::printf("foktest: %s\n", failures ? "FAIL" : "13 checks passed");
  return failures ? 1 : 0;
}
