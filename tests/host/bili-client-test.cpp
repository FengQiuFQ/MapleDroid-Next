// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../kernel/bili_client.h"

#include <cassert>
#include <cstring>

namespace {
constexpr auto program = "/private/var/containers/Bundle/Application/UUID/Bili.app/bili-universal";
constexpr auto official = "746845GC96.tv.danmaku.bilianime";
constexpr auto library = "DYLD_INSERT_LIBRARIES=/usr/libexec/idroid-bili-next.dylib";
constexpr auto mode = "IDROID_BILI_VIDEO=sample";
const char* identifier;
int reads;

bool entitlement(const char* path, const char* key, char* out, size_t capacity) {
  ++reads;
  assert(!std::strcmp(path, program) && !std::strcmp(key, "application-identifier"));
  if (!identifier) return false;
  assert(std::strlen(identifier) < capacity);
  std::strcpy(out, identifier);
  return true;
}

void check(const char* path, const char* id, bool phone, bool allowed, bool read) {
  identifier = id;
  reads = 0;
  const char* env[] = {"A=1", mode, "B=2", library};
  int n = idroid::panel::restrict_bili_profile(path, env, 4, phone, entitlement);
  assert(n == (allowed ? 4 : 2) && reads == (read ? 1 : 0));
  assert(!std::strcmp(env[0], "A=1") && !std::strcmp(env[allowed ? 2 : 1], "B=2"));
  if (allowed) assert(env[1] == mode && env[3] == library);
}
}  // namespace

int main() {
  check(program, official, true, true, true);
  check(program, "IDROIDAPPS.tv.danmaku.bilianime", true, true, true);
  check(program, nullptr, true, false, true);
  check(program, "OTHERTEAM1.tv.danmaku.bilianime", true, false, true);
  check(program, "746845GC96.tv.danmaku.bilianime.extra", true, false, true);
  check(program, "IDROIDAPPS.org.example.Other", true, false, true);
  check(program, official, false, false, false);
  check("/usr/bin/bili-universal", official, true, false, false);
  check("/App.app/PlugIns/Bili.appex/bili-universal", official, true, false, false);
  const char* custom[] = {"DYLD_INSERT_LIBRARIES=custom", mode};
  assert(idroid::panel::restrict_bili_profile(program, custom, 2, true, entitlement) == 1);
  assert(!std::strcmp(custom[0], "DYLD_INSERT_LIBRARIES=custom"));
  assert(idroid::panel::restrict_bili_profile(program, custom, 1, true, entitlement) == 1);
  const char* incomplete[] = {library};
  assert(idroid::panel::restrict_bili_profile(program, incomplete, 1, true, entitlement) == 0);
  assert(reads == 0);
}
