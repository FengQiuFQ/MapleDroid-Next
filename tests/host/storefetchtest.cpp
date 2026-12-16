// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic writes only. Build with c++ -std=c++20 tests/host/storefetchtest.cpp.
#include "store_fetch.h"

#include <cassert>
#include <string>

static void expect(std::string_view input, std::string_view group, bool prior = false) {
  char row[80];
  bool cocoa = false;
  int n = store_fetch::group(input, row, cocoa);
  assert(n >= 0 && std::string_view(row, n) == group);
  assert(cocoa == prior);
}

static void reject(std::string_view input) {
  char row[80];
  bool cocoa = false;
  assert(store_fetch::group(input, row, cocoa) < 0);
}

int main() {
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
  expect("Error Domain=ASDErrorDomain Code=+314 \"Failed to fetch\"", "4 +314\n");
  expect("Error Domain=NSCocoaErrorDomain Code=4099 \"Failed to fetch\"", "3 +4099\n");
  expect("Error Domain=AMSErrorDomain Code=314 UserInfo={\"Failed to fetch\"}", "");
  expect("prefix" + url, "");
  reject("Error Domain=OtherDomain Code=314 \"Failed to fetch\"\n" + url);
  reject("Error Domain=AMSErrorDomain Code=9999 \"Failed to fetch\"");
  reject("Error Domain=AMSErrorDomain Code=01002 \"Failed to fetch\"");
  reject("Error Domain=AMSErrorDomain Code=1002 \"Failed to fet");
  reject(std::string("x\0 ", 3) + ams);
  reject("UserInfo={\n" + ams);
  reject("prefix \"unterminated\n" + ams);
  reject(std::string(4096, ' ') + ams);
  std::string many;
  for (int i = 0; i < 10; ++i) many += url + "\n";
  reject(many);
}
