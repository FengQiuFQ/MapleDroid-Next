// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic writes only. Build with c++ -std=c++20 tests/host/storefetchtest.cpp.
#include "store_fetch.h"
#include "../../kernel/store_net.h"

#include <cassert>
#include <string>
#include <unistd.h>

static void expect(std::string_view input, std::string_view group, bool prior = false) {
  char row[80];
  bool cocoa = false;
  int n = store_fetch::group(input, row, cocoa);
  assert(n >= 0 && std::string_view(row, n) == group);
  assert(cocoa == prior);
}

static void reject(std::string_view input, int reason = -1) {
  char row[80];
  bool cocoa = false;
  assert(store_fetch::group(input, row, cocoa) == reason);
}

int main() {
  using namespace idroid::store_net;
  int fds[2];
  assert(pipe(fds) == 0);
  assert(!regular_log(fds[1]));
  close(fds[0]);
  close(fds[1]);
  assert(!regular_log(-1));
  assert(!role("/Applications/./Music.app/Music"));
  assert(role("/Applications/AppStore.app/AppStore") == 1);
  assert(role("/Applications/Music.app/Music") == 2);
  const std::string bundle = "/var/containers/Bundle/Application/00000000-abcd-ABCD-0000-000000000000";
  assert(role(bundle + "/AppStore.app/AppStore") == 1);
  assert(role("/private" + bundle + "/Music.app/Music") == 2);
  assert(!role("/tmp/AppStore.app/AppStore"));
  assert(!role(bundle + "/Music.app/Helper"));
  assert(!role(bundle + "/Other/Music.app/Music"));
  assert(!role(bundle.substr(0, bundle.size() - 1) + "x/Music.app/Music"));
  assert(option_code(0, 4, 0) == 0);
  for (int code : {0, 4, 35, 36, 37, 56, 4099}) {
    assert(!connection_error(code));
    assert(option_code(code, 4, 0) == (code ? -1 : 0));
  }
  for (int code : {49, 50, 51, 52, 53, 54, 60, 61, 64, 65}) {
    assert(connection_error(code));
    for (size_t n = 0; n < 4; ++n) assert(option_code(code, n, 0) == -2);
    assert(option_code(code, 4, 14) == -2);
    assert(option_code(code, 4, 0) == code);
    assert(option_code(code, 8, 0) == code);
  }

  const std::string ams = "Error Domain=AMSErrorDomain Code=1002 \"Failed to fetch\"";
  const std::string url = "Error Domain=NSURLErrorDomain Code=-1002 \"Failed to fetch\"";
  const std::string early = "Error Domain=NSCocoaErrorDomain Code=4099 \"unrelated\"";
  const std::string nested = "UserInfo={\n detail={value=\"}\"; child=" + ams + ";};\n " + early + "\n}";
  expect(nested, "");
  expect(nested + "\r\n" + url, "2 -1002\n");
  expect(url + " " + nested, "2 -1002\n");
  expect("UserInfo=\r\n  {\n" + ams + "\n}\n" + url, "2 -1002\n");
  expect("UserInfo={key=\"\\\"}\";\n" + ams + "\n}\n" + url, "2 -1002\n");
  expect("prefix \"line one\n" + ams + "\nend\"\n" + url, "2 -1002\n");
  expect("UserInfo={\n" + early + "\n}", "");
  expect(early, "", true);
  expect(early + "\n" + url, "2 -1002\n");
  expect(ams + "\n" + url, "1 +1002 2 -1002\n");
  reject(ams + " UserInfo=", -2);
  reject(ams + " UserInfo= \r\n\t", -2);
  expect(ams + " UserInfo={}", "1 +1002\n");
  expect("Error Domain=ASDErrorDomain Code=+314 \"Failed to fetch\"", "4 +314\n");
  expect("Error Domain=NSCocoaErrorDomain Code=4099 \"Failed to fetch\"", "3 +4099\n");
  expect("Error Domain=AMSErrorDomain Code=314 UserInfo={\"Failed to fetch\"}", "");
  expect("prefix" + url, "");
  reject("Error Domain=OtherDomain Code=314 \"Failed to fetch\"\n" + url);
  reject("Error Domain=AMSErrorDomain Code=9999 \"Failed to fetch\"");
  reject("Error Domain=AMSErrorDomain Code=01002 \"Failed to fetch\"");
  reject("Error Domain=AMSErrorDomain Code=1002 \"Failed to fet", -2);
  reject("Error Domain=AMSErrorDomain Code=-1002", -2);
  reject(std::string("x\0 ", 3) + ams);
  reject("UserInfo={\n" + ams, -2);
  reject("prefix \"unterminated\n" + ams, -2);
  reject(std::string(4096, ' ') + ams, -2);
  std::string many;
  for (int i = 0; i < 10; ++i) many += url + "\n";
  reject(many, -2);
  std::puts("storefetchtest: numeric boundaries and synthetic writes: ok");
}
