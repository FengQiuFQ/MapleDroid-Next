// SPDX-License-Identifier: GPL-3.0-or-later
// Offline QA. Adapted from Russell's fetch-6563 observer (F653 numeric format).
#pragma once

#include <cstdio>
#include <cstddef>
#include <string_view>

namespace store_fetch {

// Connection observations use Darwin errno values, independent of NSError.
// Only count the pending error when the guest got the entire SO_ERROR value.
// Reading the host option consumes it even for an empty or failed copyout.
inline bool connection_error(int code) {
  return (code >= 49 && code <= 54) || code == 60 || code == 61 || code == 64 || code == 65;
}

inline bool delivered_error(int code, size_t capacity, int copy_error) {
  return !copy_error && capacity >= sizeof(int) && connection_error(code);
}

inline unsigned domain(std::string_view name) {
  if (name == "AMSErrorDomain") return 1;
  if (name == "NSURLErrorDomain") return 2;
  if (name == "NSCocoaErrorDomain") return 3;
  if (name == "ASDErrorDomain") return 4;
  return 0;
}

inline bool allowed(int n) {
  return n == 11 || n == 12 || n == 314 || n == 4099 || (n >= 1001 && n <= 1006) ||
         n == 1009 || n == 1022 || (n >= 1200 && n <= 1206);
}

// One complete write, including all its iovecs. Positive = numeric row length,
// zero = no explicit Fetch, -1 = rejected, -2 = incomplete or too large.
// Both negative results invalidate first-error attribution. Only promote Cocoa
// from a separate earlier write. Never order pairs within a single row.
inline int group(std::string_view s, char (&row)[80], bool& cocoa) {
  constexpr std::string_view begin = "Error Domain=", key = " Code=", label = " \"Failed to fetch\"";
  constexpr std::string_view user_info = "UserInfo=";
  constexpr std::string_view alphabet = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";
  constexpr std::string_view end = " \t\r\n,;)]}";
  cocoa = false;
  if (s.size() > 4096) return -2;
  if (s.find('\0') != s.npos) return -1;
  int used = 0;
  bool quoted = false, info = false, saw_cocoa = false;
  unsigned depth = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    if (quoted && s[i] == '\\') { ++i; continue; }
    if (s[i] == '"') { quoted = !quoted; continue; }
    if (quoted) continue;
    // Descriptions and nested UserInfo dictionaries can span lines. A newline
    // starts another record only outside quotes and after the outer dictionary.
    if (info) {
      if (s[i] == '{') ++depth;
      if (s[i] == '}' && depth) --depth;
      if (!depth && (s[i] == '\r' || s[i] == '\n')) info = false;
      continue;
    }
    if (s[i] == 'U' && s.substr(i).starts_with(user_info)) {
      info = true;
      size_t value = s.find_first_not_of(" \t\r\n", i + user_info.size());
      if (value != s.npos && s[value] == '{') {
        depth = 1;
        i = value;
      }
      continue;
    }
    if (s[i] != 'E' || !s.substr(i).starts_with(begin)) continue;
    if (i && std::string_view(" \t\n\r{[(=:,").find(s[i - 1]) == s.npos) continue;
    auto tail = s.substr(i + begin.size());
    size_t len = tail.find_first_not_of(alphabet);
    if (len == tail.npos) return -2;
    if (!len || !tail.substr(len).starts_with(key)) continue;
    unsigned id = domain(tail.substr(0, len));
    tail.remove_prefix(len + key.size());
    bool negative = tail.starts_with('-');
    if (negative || tail.starts_with('+')) tail.remove_prefix(1);
    size_t n = tail.find_first_not_of("0123456789");
    if (n == tail.npos) return -2;
    auto detail = tail.substr(n);
    if (!detail.starts_with(label)) {
      if (detail.size() >= 2 && label.starts_with(detail)) return -2;
      if (id == 3 && !negative && tail.substr(0, n) == "4099" && end.find(detail.front()) != s.npos)
        saw_cocoa = true;
      continue;
    }
    if (detail.size() > label.size() && end.find(detail[label.size()]) == s.npos) continue;
    if (!id || !n || n > 4 || tail.front() == '0') return -1;
    int code = 0;
    for (char c : tail.substr(0, n)) code = code * 10 + c - '0';
    if (!allowed(code)) return -1;
    int m = std::snprintf(row + used, sizeof row - used, "%u %+d ", id, negative ? -code : code);
    if (m < 1 || size_t(m) >= sizeof row - used) return -2;
    used += m;
  }
  if (quoted || depth) return -2;
  if (used) row[used - 1] = '\n';
  cocoa = !used && saw_cocoa;
  return used;
}

}  // namespace store_fetch
