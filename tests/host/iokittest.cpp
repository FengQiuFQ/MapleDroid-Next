// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of IOKit's registry and property tables (kernel/iokit.cpp): a registry made
// from a small tree answers the registry MIG routines as XNU's IOUserClient does.
//   scripts/test-host.sh
#include <pthread.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "../../kernel/battery.h"
#include "../../kernel/commpage.h"
#include "../../kernel/fairplay.h"
#include "../../kernel/gpu.h"
#include "../../kernel/hostlink.h"
#include "../../kernel/identity.h"
#include "../../kernel/iokit.h"
#include "../../kernel/ipc.h"
#include "../../kernel/iosurface.h"
#include "../../kernel/log.h"
#include "../../kernel/mig.h"
#include "../../kernel/path.h"
#include "../../kernel/proc.h"
#include "../../kernel/scaler.h"
#include "../../kernel/shm.h"
#include "../../kernel/trap.h"
#include "../../kernel/vm.h"

// Count the production relay's receives without adding hooks to kernel code.
// Linux recv is recvfrom with no source address; only the calling test thread
// enables the counter, so the provider's request reads are not included.
static thread_local unsigned* relay_receives;
extern "C" ssize_t recv(int fd, void* buffer, size_t size, int flags) {
  if (relay_receives) ++*relay_receives;
  return recvfrom(fd, buffer, size, flags, nullptr, nullptr);
}
// glibc can route fixed-size header receives through its checked entry point.
// Preserve that bounds check and count the same production read exactly once.
extern "C" ssize_t __recv_chk(int fd, void* buffer, size_t size, size_t room, int flags) {
  if (size > room) abort();
  return recv(fd, buffer, size, flags);
}

// The rest of the kernel is not part of this unit: the host hooks iokit.cpp links against
// are stubbed here; the shared arena and its lock are the real ones (kernel/shm.cpp), and
// so is path resolution (kernel/path.cpp), which finds the registry.
namespace idroid {

char g_exe_path[path::kMax] = {};

static int g_thread_spawns = 0;
int create_host_thread(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*) {
  ++g_thread_spawns;
  return 0;
}

namespace vm {
int map_anon(uint64_t* addr, uint64_t size, uint64_t, uint32_t, int) {
  static uint32_t queues[2][0x10000 / sizeof(uint32_t)];
  static unsigned used;
  if (size != sizeof queues[0] || used == 2) return 1;
  *addr = reinterpret_cast<uint64_t>(queues[used++]);
  return 0;
}
int deallocate(uint64_t, uint64_t) { return 0; }
}  // namespace vm

static bool g_test_mac = false;

namespace loader {
uint32_t g_platform = 2;
}  // namespace loader

namespace identity {
static Identity g_test_identity;
unsigned display_scale() { return 2; }
bool mac() { return g_test_mac; }
const Identity& get() { return g_test_identity; }
}  // namespace identity

namespace proc {
Transfers& transfers() {
  static Transfers t{};
  return t;
}
int32_t self_pid() { return 0; }
bool image_of(int32_t, char*, size_t, ExecImage*) { return false; }
}  // namespace proc

namespace commpage {
static int time_reads;
uint64_t absolute_time() { ++time_reads; return 0; }
}  // namespace commpage

namespace gpu {
bool available = false, excluded = false;
bool present() { return available; }
bool hosted = false;
bool has_host() { return hosted; }
bool kept_from(const char* name) { return excluded && !strcmp(name, "cameracaptured"); }
bool kept_from_here() { return excluded; }
int32_t open(uint32_t) { return 0; }
void close(uint32_t) {}
int32_t method(uint32_t type, uint32_t selector, const std::vector<uint64_t>&, const std::string&, uint64_t room,
               std::vector<uint64_t>& scalars, std::vector<uint8_t>& bytes) {
  if (type != kBundleClient || scalars.size() != 1) return 1;
  scalars[0] = room;
  bytes.clear();
  if (selector) bytes = {1, 2, 3};
  return 0;
}
uint64_t event_port_open() { return 0; }
int32_t event_method(uint64_t, uint32_t, const std::vector<uint64_t>&, std::vector<uint64_t>&) { return 0; }
bool event_wait(uint64_t, uint64_t, uint32_t) { return true; }
void event_signal(uint64_t, uint64_t) {}
gpulink::SwapResult swap_surface(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t, uint32_t, uint64_t, uint64_t) {
  return gpulink::SwapResult::Separate;
}
bool present_surface(uint32_t, bool*, uint64_t, uint64_t) { return false; }
}  // namespace gpu

static int g_changed_calls = 0;
static uint32_t g_brightness_calls, g_brightness_slider;

static struct {
  int img_calls = 0;
  uint32_t img_w = 0, img_h = 0;
  uint8_t img_px0[4] = {};
  int pos_calls = 0;
  int32_t x = 0, y = 0;
  uint32_t w = 0, h = 0, pw = 0, ph = 0;
  bool visible = false;
} g_cursor_rec;

namespace hostlink {
int g_refresh_hz = 60;
static InputSink deliver_input;
void start() {}
void set_input_sink(InputSink sink) { deliver_input = sink; }
void power(bool) {}
void brightness(uint32_t slider) { ++g_brightness_calls; g_brightness_slider = slider; }
void sensor_interval(Sensor, uint32_t) {}
void set_scanout(bool (*)(Picture*), void (*)()) {}
void changed(bool) { ++g_changed_calls; }
void cursor_image(uint32_t w, uint32_t h, const uint8_t* rgba) {
  ++g_cursor_rec.img_calls;
  g_cursor_rec.img_w = w;
  g_cursor_rec.img_h = h;
  if (rgba) memcpy(g_cursor_rec.img_px0, rgba, 4);
}
void cursor_pos(int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t pw, uint32_t ph, bool vis) {
  ++g_cursor_rec.pos_calls;
  g_cursor_rec.x = x;
  g_cursor_rec.y = y;
  g_cursor_rec.w = w;
  g_cursor_rec.h = h;
  g_cursor_rec.pw = pw;
  g_cursor_rec.ph = ph;
  g_cursor_rec.visible = vis;
}
}  // namespace hostlink

namespace battery {
bool g_enabled = false;
int g_interest_calls = 0;
bool enabled() { return g_enabled; }
bool current(Report*, int64_t*) { return false; }
uint64_t add_interest(uint32_t, const uint64_t[8], uint64_t) {
  ++g_interest_calls;
  return 0xBEEF;
}
}  // namespace battery

namespace trap {
// Only the explicit output fixture accepts a copy. Other registry tests have no
// writable guest mapping, including addresses that happen to fall in its range.
static uint8_t* output;
static size_t output_size;
bool copy_out(uint64_t dst, const void* src, size_t n) {
  if (!output || dst != reinterpret_cast<uint64_t>(output) || n > output_size) return false;
  if (n) memcpy(output, src, n);
  return true;
}
}  // namespace trap

namespace wifi {
bool enabled() { return false; }
}  // namespace wifi

static uint8_t g_fake_cursor_bgra[128 * 128 * 4];
static uint8_t g_fake_desktop_bgra[64 * 64 * 4];

namespace iosurface {
bool hold(uint32_t id, Props* out, void** base) {
  if (!out || !base) return false;
  if (id == 9) {
    *out = Props{};
    out->width = 128;
    out->height = 128;
    out->bytes_per_row = 128 * 4;
    out->bytes_per_element = 4;
    out->element_width = 1;
    out->element_height = 1;
    out->alloc_size = sizeof g_fake_cursor_bgra;
    out->pixel_format = 0x42475241u;  // 'BGRA'
    *base = g_fake_cursor_bgra;
    return true;
  }
  if (id == 7) {
    *out = Props{};
    out->width = 64;
    out->height = 64;
    out->bytes_per_row = 64 * 4;
    out->bytes_per_element = 4;
    out->element_width = 1;
    out->element_height = 1;
    out->alloc_size = sizeof g_fake_desktop_bgra;
    out->pixel_format = 0x42475241u;  // 'BGRA'
    *base = g_fake_desktop_bgra;
    return true;
  }
  return false;
}
void unhold(uint32_t) {}
void cpu_reads(uint32_t) {}
void cpu_writes(uint32_t) {}
static int g_surface_create_calls = 0;
static Props g_last_surface_props{};
int32_t method(uint32_t selector, const std::vector<uint64_t>&, const std::string&, const Props* props,
               std::vector<uint64_t>&, std::vector<uint8_t>&) {
  if (selector == 0 && props) {
    ++g_surface_create_calls;
    g_last_surface_props = *props;
    return 0;
  }
  return -1;
}
uint64_t trap(uint32_t, const uint64_t*) { return 0; }
}  // namespace iosurface

namespace scaler {
static int transfers;
int32_t method(uint32_t, const std::string&) { ++transfers; return 0; }
bool knows(const iosurface::Props&) { return false; }
void copy(const iosurface::Props&, const uint8_t*, Rect, const iosurface::Props&, uint8_t*, Box, uint32_t, bool) {}
}  // namespace scaler

namespace ipc {
constexpr uint32_t kTestEvent = 0x1234;
mig::Kobj kobject_of(uint32_t name, uint64_t* data) {
  if (name == kTestEvent) {
    if (data) *data = gpu::kEventPortTag | 1;
    return mig::Kobj::kIoConnect;
  }
  if (name >= 0x4000) {
    if (data) *data = name - 0x4000;
    return mig::Kobj::kIoObject;
  }
  return mig::Kobj::kNone;
}
uint32_t kobject_port(mig::Kobj, uint64_t data) { return 0x4000 + static_cast<uint32_t>(data); }
uint32_t io_object_port(uint32_t node) { return 0x4000 + node; }
uint64_t kernel_send(uint32_t, uint32_t, const uint8_t*, uint32_t, uint64_t) { return 0; }
}  // namespace ipc

}  // namespace idroid

using namespace idroid;

// ---- a small OSSerializeBinary writer, for the registry file ------------------------------
// The format kernel/iokit.cpp reads (tools/fwprep/registry.go writes it): a 0xd3
// signature, then objects whose tag word is the type, the length and, on the last object
// of a collection, the end bit. A number's payload is always 8 bytes (XNU's
// OSSerializeBinary), a symbol's length counts its NUL, and payloads pad to 4.

struct Val {
  enum Kind { kStr, kNum, kBool, kData, kDict, kArr } kind = kStr;
  std::string s;
  uint64_t n = 0;
  uint32_t bits = 64;
  bool b = false;
  std::vector<std::pair<std::string, Val>> dict;
  std::vector<Val> arr;
  Val() = default;
  explicit Val(const char* x) : kind(kStr), s(x) {}
  Val(std::string x) : kind(kStr), s(std::move(x)) {}
  Val(uint64_t x) : kind(kNum), n(x) {}
  Val(int x) : kind(kNum), n(static_cast<uint64_t>(x)) {}
  Val(bool x) : kind(kBool), b(x) {}
  static Val f64(double d) {
    Val v;
    v.kind = kNum;
    v.bits = 63;
    memcpy(&v.n, &d, 8);
    return v;
  }
  static Val f32(float f) {
    Val v;
    v.kind = kNum;
    v.bits = 31;
    memcpy(&v.n, &f, 4);
    return v;
  }
  static Val data(std::string x) { Val v; v.kind = kData; v.s = std::move(x); return v; }
  static Val dictOf(std::vector<std::pair<std::string, Val>> x) { Val v; v.kind = kDict; v.dict = std::move(x); return v; }
  static Val arrOf(std::vector<Val> x) { Val v; v.kind = kArr; v.arr = std::move(x); return v; }
};

static void put32(std::string& o, uint32_t w) { o.append(reinterpret_cast<const char*>(&w), 4); }
static void put64(std::string& o, uint64_t w) { o.append(reinterpret_cast<const char*>(&w), 8); }
static void putBytes(std::string& o, const char* p, size_t n) {
  o.append(p, n);
  while (o.size() & 3) o.push_back(0);
}

static void encode(const Val& v, bool last, std::string& o) {
  const uint32_t end = last ? 0x80000000u : 0;
  switch (v.kind) {
    case Val::kStr:
      put32(o, 0x09000000u | end | static_cast<uint32_t>(v.s.size()));
      putBytes(o, v.s.data(), v.s.size());
      break;
    case Val::kData:
      put32(o, 0x0a000000u | end | static_cast<uint32_t>(v.s.size()));
      putBytes(o, v.s.data(), v.s.size());
      break;
    case Val::kNum:
      put32(o, 0x04000000u | end | v.bits);
      o.append(reinterpret_cast<const char*>(&v.n), 8);
      break;
    case Val::kBool:
      put32(o, 0x0b000000u | end | (v.b ? 1u : 0u));
      break;
    case Val::kDict:
      // The last value of a collection carries the end bit, and so does a collection
      // that is itself the last object of its parent (XNU OSSerializeBinary).
      put32(o, 0x01000000u | end | static_cast<uint32_t>(v.dict.size()));
      for (size_t i = 0; i < v.dict.size(); ++i) {
        put32(o, 0x08000000u | static_cast<uint32_t>(v.dict[i].first.size() + 1));
        putBytes(o, v.dict[i].first.c_str(), v.dict[i].first.size() + 1);
        encode(v.dict[i].second, i + 1 == v.dict.size(), o);
      }
      break;
    case Val::kArr:
      put32(o, 0x02000000u | end | static_cast<uint32_t>(v.arr.size()));
      for (size_t i = 0; i < v.arr.size(); ++i) encode(v.arr[i], i + 1 == v.arr.size(), o);
      break;
  }
}

// ---- requests -----------------------------------------------------------------------------

static void putCStr(std::string& o, const char* x) {
  put32(o, 0);
  put32(o, static_cast<uint32_t>(strlen(x) + 1));
  o.append(x, strlen(x) + 1);
  while (o.size() & 3) o.push_back(0);
}

static int32_t ask(uint32_t id, uint32_t kobj_data, const std::string& data, std::string* payload = nullptr,
                   mig::Kobj kind = mig::Kobj::kIoObject, std::vector<uint32_t>* ports = nullptr,
                   std::string* ool = nullptr) {
  mig::Request rq{};
  rq.id = id;
  rq.kobj_data = kobj_data;
  // Missing-call diagnostics inspect the same body/header fields as a parsed MIG request.
  std::string body(8, 0);  // NDR before the inline method arguments.
  body[4] = 1;  // little endian
  body += data;
  rq.body = reinterpret_cast<const uint8_t*>(body.data());
  rq.size = 24 + static_cast<uint32_t>(body.size());
  rq.data = rq.body + 8;
  rq.data_size = static_cast<uint32_t>(data.size());
  mig::ReplySpec out;
  if (!iokit::serve(kind, rq, out)) return 0x7fffffff;
  if (payload) payload->assign(out.payload.begin(), out.payload.end());
  if (ports) *ports = out.ports;
  if (ool) {
    if (out.has_ool && out.ool && out.ool_len)
      ool->assign(reinterpret_cast<const char*>(out.ool), out.ool_len);
    else
      ool->clear();
  }
  return out.ret;
}

static std::string cstrFrom(const std::string& payload) {
  if (payload.size() < 8) return {};
  uint32_t n = 0;
  memcpy(&n, payload.data() + 4, 4);
  if (8 + n > payload.size()) return {};
  std::string s = payload.substr(8, n);
  while (!s.empty() && s.back() == 0) s.pop_back();
  return s;
}

static std::string inbandFrom(const std::string& payload) {
  if (payload.size() < 4) return {};
  uint32_t n = 0;
  memcpy(&n, payload.data(), 4);
  if (4 + n > payload.size()) return {};
  return payload.substr(4, n);
}

static uint32_t u32At(const std::string& s, size_t at) {
  uint32_t v = 0;
  memcpy(&v, s.data() + at, 4);
  return v;
}

static int failures;

static void expect(const char* what, int32_t got, int32_t want) {
  if (got != want) {
    printf("FAIL %s: %#x, want %#x\n", what, static_cast<uint32_t>(got), static_cast<uint32_t>(want));
    ++failures;
  } else {
    printf("ok   %s: %#x\n", what, static_cast<uint32_t>(got));
  }
}

static constexpr int32_t kIOReturnIPCError = static_cast<int32_t>(0xe00002bf);
static constexpr int32_t kIOReturnNoResources = static_cast<int32_t>(0xe00002be);
static constexpr int32_t kIOReturnNotFound = static_cast<int32_t>(0xe00002f0);

static Val hid_node(const char* name, int id, int page, int usage) {
  return Val::dictOf({
      {"name", Val(name)},
      {"class", Val("IOHIDEventDriver")},
      {"chain", Val::arrOf({Val("IOHIDEventDriver"), Val("IOHIDEventService"), Val("IOService")})},
      {"id", Val(id)},
      {"planes", Val(1)},
      {"props", Val::dictOf({{"PrimaryUsagePage", Val(page)}, {"PrimaryUsage", Val(usage)}})},
  });
}

static mig::ReplySpec hid_request(uint32_t routine, mig::Kobj kind, uint64_t obj, uint32_t arg = 0) {
  mig::Request rq{};
  rq.id = routine;
  rq.kobj_data = obj;
  rq.data = reinterpret_cast<const uint8_t*>(&arg);
  rq.data_size = sizeof arg;
  if (routine == 2818) {
    rq.nports = 1;
    rq.ports[0] = 42;
  }
  mig::ReplySpec out;
  if (!iokit::serve(kind, rq, out)) out.ret = 0x7fffffff;
  return out;
}

static uint32_t* open_hid_queue(uint64_t node, uint64_t& conn) {
  auto opened = hid_request(2862, mig::Kobj::kIoObject, node, 0x65737563 /* esuc */);
  if (opened.ret || opened.ports.size() != 1) return nullptr;
  if (ipc::kobject_of(opened.ports[0], &conn) == mig::Kobj::kNone) return nullptr;
  auto mapped = hid_request(2863, mig::Kobj::kIoConnect, conn);
  if (mapped.ret || mapped.payload.size() < 16) return nullptr;
  uint64_t addr;
  memcpy(&addr, mapped.payload.data(), sizeof addr);
  return reinterpret_cast<uint32_t*>(addr);
}

static void test_touch_startup() {
  using Input = hostlink::Input;
  uint64_t pointer_conn, touch_conn;
  const auto* pointer = open_hid_queue(2, pointer_conn);
  if (!pointer || !hostlink::deliver_input || hid_request(2818, mig::Kobj::kIoConnect, pointer_conn).ret) {
    expect("open and arm pointer queue", 0, 1);
    return;
  }
  auto send = [](Input::Kind kind, int source, uint32_t finger, uint32_t phase, uint64_t time_ns = 0) {
    hostlink::deliver_input({.kind = kind, .source = source, .a = finger, .b = phase,
                             .x = .5f, .y = .5f, .time_ns = time_ns});
  };
  auto tap_trackpad = [&](uint64_t down_ns) {
    uint32_t offset = pointer[2];
    send(Input::kTrackpad, 2, 0, 0, down_ns);
    const bool quiet_on_down = pointer[2] == offset;
    send(Input::kTrackpad, 2, 0, 2, down_ns + 50'000'000);
    if (!quiet_on_down) return false;

    // A queue entry has a size word, a 28-byte event header and a 48-byte pointer report.
    // Use the entry size to skip the button child when advancing to the next report.
    constexpr uint32_t kMinReportBytes = 28 + 48;
    constexpr uint32_t kButtonMaskWord = (28 + 40) / sizeof(uint32_t);
    const uint32_t end = pointer[2];
    for (uint32_t mask : {1u, 0u}) {
      if (end - offset < sizeof(uint32_t) + kMinReportBytes) return false;
      const uint32_t* entry = pointer + 3 + offset / sizeof(uint32_t);
      const uint32_t size = entry[0];
      if (size < kMinReportBytes || size % sizeof(uint32_t) || size > end - offset - sizeof(uint32_t))
        return false;
      if (entry[1 + kButtonMaskWord] != mask) return false;
      offset += sizeof(uint32_t) + size;
    }
    return offset == end;
  };

  // Keep the taps a second apart so the second cannot start a tap-and-drag.
  send(Input::kTouch, 1, 1, 0);  // touchscreen exists but isn't open yet
  expect("explicit trackpad tap works before touchscreen opens", tap_trackpad(1'000'000'000), 1);
  const auto* touch = open_hid_queue(3, touch_conn);
  if (!touch) {
    expect("open touchscreen queue", 0, 1);
    return;
  }
  send(Input::kTouch, 1, 0, 0);  // even an open queue is not ready before its notification port
  expect("arm touchscreen queue", hid_request(2818, mig::Kobj::kIoConnect, touch_conn).ret, 0);
  send(Input::kTouch, 1, 0, 1);
  send(Input::kTouch, 1, 0, 2);
  send(Input::kTouch, 1, 1, 3);
  expect("discarded direct downs produce no orphan moves, ups or cancels", touch[2], 0);
  expect("trackpad still emits a left-click after the early touch ends", tap_trackpad(2'000'000'000), 1);
  uint32_t pointer_tail = pointer[2];
  send(Input::kTouch, 1, 0, 0);
  uint32_t touch_down_tail = touch[2];
  send(Input::kTouch, 1, 0, 2);
  expect("ready touchscreen receives both down and up", touch_down_tail != 0 && touch[2] > touch_down_tail, 1);
  expect("ready direct touch does not move the trackpad queue", pointer[2], pointer_tail);

  // One size word, hand, then one child per slot. Each element has a 28-byte header
  // and a 160-byte digitizer event with an unaligned double at offset 64.
  auto pressure = [&](uint32_t word, uint32_t phase, unsigned child) {
    Input in{.kind = Input::kTouch, .source = 1, .b = phase, .x = .5f, .y = .5f};
    hostlink::decode_contact(in, word);
    uint32_t before = touch[2];
    hostlink::deliver_input(in);
    uint32_t pos = before + 4 + (1 + child) * (28 + 160) + 28 + 64;
    if (touch[2] < pos + sizeof(double)) return -1.0;
    double value;
    memcpy(&value, reinterpret_cast<const char*>(touch + 3) + pos, sizeof value);
    return value;
  };
  expect("stylus pressure down", pressure(0x50ffff00, 0, 0) == 1, 1);
  expect("second finger preserves pen", pressure(1, 0, 0) == 1, 1);
  expect("finger has no pressure", pressure(1, 2, 1) == 0, 1);
  double half = pressure(0x50800000, 1, 0);
  expect("pressure changes without motion", half > .5 && half < .501, 1);
  expect("cancel clears pressure", pressure(0x50ffff00, 3, 0) == 0, 1);
  expect("new finger reuses pen slot", pressure(0, 0, 0) == 0, 1);
  send(Input::kTouch, 1, 0, 2);
  const uint32_t saved = g_log_mask;
  for (bool trace : {false, true}) {
    g_log_mask = trace ? static_cast<uint32_t>(Log::kFrames) : 0;
    commpage::time_reads = 0;
    for (uint32_t phase : {0u, 1u, 2u}) send(Input::kTouch, 1, 0, phase);
    expect(trace ? "only a move samples arrival time" : "one timestamp per touch event",
           commpage::time_reads, trace ? 4 : 3);
  }
  g_log_mask = saved;
}

// A request that answers with one port: what it names.
static uint64_t ask_port(uint32_t id, mig::Kobj kind, uint64_t kobj_data, const std::string& data = {}) {
  mig::Request rq{};
  rq.id = id;
  rq.kobj_data = kobj_data;
  rq.data = reinterpret_cast<const uint8_t*>(data.data());
  rq.data_size = static_cast<uint32_t>(data.size());
  mig::ReplySpec out;
  if (!iokit::serve(kind, rq, out) || out.ret || out.ports.size() != 1 || out.ports[0] < 0x4000) return ~0ull;
  return out.ports[0] - 0x4000;
}

static uint64_t service_node(const char* name) {
  std::string path;
  putCStr(path, (std::string("IOService:/") + name).c_str());
  return ask_port(2809, mig::Kobj::kIoMain, 0, path);
}

static void test_method_fallbacks(const char* directory) {
  constexpr int32_t unsupported = static_cast<int32_t>(0xe00002c7);
  // Use the fixture's writable directory: tmpfile() may select O_TMPFILE, which the
  // ARM64 host runner does not provide. Unlink the opened capture immediately.
  const std::string trace_path = std::string(directory) + "/scaler-trace";
  FILE* trace = fopen(trace_path.c_str(), "w+b");
  if (trace) unlink(trace_path.c_str());
  if (!trace) {
    expect("open scaler diagnostics capture", 0, 1);
    return;
  }
  const int old_log = dup(kLogFd);
  if (dup2(fileno(trace), kLogFd) < 0) {
    if (old_log >= 0) close(old_log);
    fclose(trace);
    expect("redirect scaler diagnostics", 0, 1);
    return;
  }
  const uint32_t old_mask = g_log_mask;
  g_log_mask = static_cast<uint32_t>(Log::kMissing);
  auto open = [](const char* name) {
    return ask_port(2862, mig::Kobj::kIoObject, service_node(name), std::string(4, 0));
  };
  const auto driver = open("AppleM2ScalerCSCDriver");
  const auto store = open("AppleKeyStore");
  expect("open scaler and key store", driver != ~0ull && store != ~0ull, 1);
  if (driver == ~0ull || store == ~0ull) {
    g_log_mask = old_mask;
    if (old_log >= 0) { dup2(old_log, kLogFd); close(old_log); }
    else close(kLogFd);
    fclose(trace);
    return;
  }
  auto call = [](uint32_t conn, uint32_t selector, uint64_t scalar, const std::string& bytes,
                 std::string* reply = nullptr, uint32_t count = 1) {
    std::string req;
    put32(req, selector);
    put32(req, count);
    for (uint32_t i = 0; i < count; ++i) put64(req, i + 1 == count ? scalar : 0);
    put32(req, static_cast<uint32_t>(bytes.size()));
    putBytes(req, bytes.data(), bytes.size());
    req.append(16, 0);  // out-of-line input
    put32(req, reply ? 32 : 0);
    req.append(20, 0);  // scalar and out-of-line outputs
    return ask(2865, conn, req, reply, mig::Kobj::kIoConnect);
  };
  std::string transfer(0x1b0, 0);
  strcpy(g_exe_path, "/usr/libexec/backboardd");
  expect("CPU-only backboardd", call(driver, 1, 0, transfer), 0);
  gpu::available = true;
  expect("record-only backboardd stays on CPU", call(driver, 1, 0, transfer), 0);
  expect("record-only still rejects shared events", call(driver, 1, ipc::kTestEvent, transfer), unsupported);
  gpu::hosted = true;
  expect("Metal backboardd falls back", call(driver, 1, 0, transfer), unsupported);
  gpu::hosted = false;
  expect("exited host allows event-free CPU transfer", call(driver, 1, 0, transfer), 0);
  expect("exited host still rejects shared events", call(driver, 1, ipc::kTestEvent, transfer), unsupported);
  expect("unsupported extended transfer", call(driver, 1, 0, transfer + "more"), unsupported);
  expect("event in final scalar slot", call(driver, 1, ipc::kTestEvent, transfer, nullptr, 16), unsupported);
  expect("oversized scalar list rejected", call(driver, 1, 0, transfer, nullptr, 17), unsupported);
  gpu::hosted = true;
  gpu::excluded = true;
  expect("excluded backboardd stays on CPU", call(driver, 1, 0, transfer), 0);
  gpu::excluded = false;
  strcpy(g_exe_path, "/usr/libexec/backboardd-helper");
  expect("only exact basename matches", call(driver, 1, 0x4001, transfer), 0);
  expect("scalar GPU event", call(driver, 1, ipc::kTestEvent, transfer), unsupported);
  memcpy(transfer.data() + 0x1ac, &ipc::kTestEvent, 4);
  expect("last in-band GPU event", call(driver, 1, 0, transfer), unsupported);
  expect("unsupported transfers never reached CPU scaler", scaler::transfers, 5);
  g_log_mask = old_mask;
  if (old_log >= 0) { dup2(old_log, kLogFd); close(old_log); }
  else close(kLogFd);
  rewind(trace);
  char logged[8192]{};
  const size_t logged_size = fread(logged, 1, sizeof logged - 1, trace);
  fclose(trace);
  const std::string diagnostics(logged, logged_size);
  for (const char* reason : {"backboardd-metal field 0", "request-layout field 0", "scalar-event field 15",
                             "inband-event field 428"})
    expect((std::string("scaler gate reports ") + reason).c_str(), diagnostics.find(reason) != std::string::npos, 1);
  gpu::hosted = false;
  gpu::available = false;
  g_exe_path[0] = 0;

  std::string reply;
  expect("unsupported reference key", call(store, 43, 0, {}, &reply), unsupported);
  expect("no reference key reply bytes", reply.empty(), 1);
  expect("existing device state method", call(store, 17, 0, {}, &reply), 0);
}

// The bundle advertises room for a full reply even when returning few or no bytes.
static void gpu_replies() {
  std::string match, type;
  putCStr(match, "<dict><key>IOProviderClass</key><string>RgfxAccelerator</string></dict>");
  const auto iter = ask_port(2804, mig::Kobj::kIoObject, 0, match);
  const auto node = ask_port(2802, mig::Kobj::kIoIterator, iter);
  put32(type, gpu::kBundleClient);
  const auto conn = ask_port(2862, mig::Kobj::kIoObject, node, type);
  expect("open GPU bundle", conn != ~0ull, 1);
  if (conn == ~0ull) return;
  for (uint32_t selector : {0u, 1u}) {
    std::string req, reply, want;
    put32(req, selector);
    req.append(24, 0);  // no scalars, inline bytes or out-of-line input
    put32(req, 128);
    put32(req, 1);
    req.append(16, 0);
    put32(want, selector ? 3 : 0);
    if (selector) want.append("\1\2\3\0", 4);  // padded to a MIG word
    put32(want, 1);
    put32(want, 128);
    want.append(12, 0);  // scalar high word and out-of-line size
    expect("GPU bundle method", ask(2865, conn, req, &reply, mig::Kobj::kIoConnect), 0);
    expect(selector ? "short GPU reply" : "empty GPU reply", reply == want, 1);
    if (selector) {
      // An undersized out-of-line destination must fail before the write.
      req.resize(req.size() - 16);
      put32(req, 0);
      put32(req, 1);
      put32(req, 2);
      put32(req, 0);
      expect("GPU out-of-line limit", ask(2865, conn, req, &reply, mig::Kobj::kIoConnect),
             static_cast<int32_t>(0xe00002c2));
    }
  }
}

// Init and lazy calls must use the same product as hw.product, including Mac guests.
static void fairplay_models() {
  for (bool eager : {false, true}) {
    for (const char* model : {"iPhone14,7", "iPad13,8", "MacBookAir10,1"}) {
      const pid_t child = fork();
      if (child == 0) {
        loader::g_platform = !strcmp(model, "MacBookAir10,1") ? 1 : 2;
        const char* identity_model = loader::g_platform == 1 ? "iPhone14,7" : model;
        snprintf(identity::g_test_identity.machine, sizeof identity::g_test_identity.machine, "%s", identity_model);
        if (eager) fairplay::init();
        uint32_t room = fairplay::kDeviceTypeWireSize;
        std::vector<uint8_t> bytes;
        if (fairplay::call(26, {}, &room, &bytes) || room != fairplay::kDeviceTypeWireSize ||
            bytes.size() != room) _exit(1);
        std::string want(model);
        want.resize(fairplay::kDeviceTypeWireSize - 4, 0);
        if (memcmp(bytes.data() + 4, want.data(), want.size())) _exit(2);
        const std::vector<uint8_t> full = bytes;
        room = fairplay::kStatusWordSize;
        if (fairplay::call(26, {}, &room, &bytes) || room != fairplay::kStatusWordSize ||
            bytes.size() != room || memcmp(full.data(), bytes.data(), room)) _exit(3);
        _exit(0);
      }
      int status = 0;
      expect(eager ? "FairPlay eager product matches hw.product" : "FairPlay lazy product matches hw.product",
             child > 0 && waitpid(child, &status, 0) == child && status == 0, 1);
    }
  }
}

// Exercise actual Unix relay framing, not a substitute for its production size checks.
static void fairplay_relay(const char* root) {
  // Unix socket paths are short even when the registry fixture's TMPDIR is long.
  char short_root[64];
  snprintf(short_root, sizeof short_root, "%s/fprelay.XXXXXX",
           access("/data/local/tmp", W_OK) == 0 ? "/data/local/tmp" : "/tmp");
  if (!mkdtemp(short_root)) {
    expect("create short relay root", false, 1);
    return;
  }
  const std::string private_dir = std::string(short_root) + "/private";
  const std::string var_dir = private_dir + "/var";
  const std::string run = var_dir + "/run";
  const std::string var = std::string(short_root) + "/var";
  auto cleanup = [&] {
    path::set_root(root);
    unlink(var.c_str());
    rmdir(run.c_str());
    rmdir(var_dir.c_str());
    rmdir(private_dir.c_str());
    rmdir(short_root);
  };
  if (mkdir(private_dir.c_str(), 0700) || mkdir(var_dir.c_str(), 0700) ||
      mkdir(run.c_str(), 0700) || symlink("private/var", var.c_str())) {
    expect("create relay fixture directories", false, 1);
    cleanup();
    return;
  }
  path::set_root(short_root);
  char socket_path[path::kMax]{};
  expect("resolve relay fixture path", path::resolve("/var/run/idroid-fairplay.sock", true, socket_path), 0);
  struct Case {
    uint32_t status, length, room, expected;
    bool body;
    const char* name;
  };
  const Case cases[] = {
      {0, 3, 8, 0, true, "relay preserves in-range success"},
      {0, 9, 8, fairplay::kIOReturnNoSpace, true, "relay rejects oversized success instead of truncating"},
      {0, 9, 8, fairplay::kIOReturnNoSpace, false, "relay rejects oversized header without waiting for body"},
      {0, fairplay::kRelayMaxReply, UINT32_MAX, 0, true, "relay accepts its maximum payload"},
      {0, fairplay::kRelayMaxReply + 1, UINT32_MAX, fairplay::kIOReturnNoSpace, false,
       "relay rejects payload beyond transport limit despite large caller capacity"},
      {fairplay::kIOReturnBadArgument, UINT32_MAX, 8, fairplay::kIOReturnBadArgument, false,
       "relay preserves errors without reading oversized bodies"},
      {fairplay::kIOReturnUnsupported, 0, 8, fairplay::kIOReturnUnsupported, false,
       "relay preserves empty error status"},
      {0, 0, 0, 0, false, "relay accepts empty success"},
  };
  for (const auto& c : cases) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (strlen(socket_path) >= sizeof addr.sun_path) {
      expect("relay fixture path fits Unix socket", false, 1);
      if (fd >= 0) close(fd);
      break;
    }
    memcpy(addr.sun_path, socket_path, strlen(socket_path) + 1);
    if (fd < 0 || bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) || listen(fd, 1)) {
      expect("listen relay fixture", false, 1);
      if (fd >= 0) close(fd);
      unlink(socket_path);
      break;
    }
    const pid_t child = fork();
    if (child == 0) {
      alarm(3);
      const int client = accept4(fd, nullptr, nullptr, SOCK_CLOEXEC);
      uint32_t request[3]{};
      if (client < 0 || recv(client, request, sizeof request, MSG_WAITALL) != sizeof request ||
          request[0] != 21 || request[1] != 1 || request[2] != c.room) _exit(1);
      uint8_t input;
      if (recv(client, &input, 1, MSG_WAITALL) != 1 || input != 0xff) _exit(2);
      const uint32_t header[] = {c.status, c.length};
      if (send(client, header, sizeof header, MSG_NOSIGNAL) != sizeof header) _exit(3);
      if (c.body) {
        std::vector<uint8_t> body(c.length);
        for (size_t i = 0; i < body.size(); ++i) body[i] = i % 251 + 1;
        (void)send(client, body.data(), body.size(), MSG_NOSIGNAL);
      }
      close(client);
      close(fd);
      _exit(0);
    }
    close(fd);
    std::vector<uint8_t> bytes{0xa5};
    uint32_t room = c.room;
    unsigned receives = 0;
    relay_receives = &receives;
    const uint32_t ret = fairplay::call(21, {0xff}, &room, &bytes);
    relay_receives = nullptr;
    expect("relay reads only the permitted header/body", receives,
           c.expected == 0 && c.length > 0 ? 2 : 1);
    bool body_ok = bytes.size() == c.length;
    for (size_t i = 0; i < bytes.size(); ++i)
      if (bytes[i] != i % 251 + 1) body_ok = false;
    const bool output_ok = c.expected == 0
        ? room == c.length && body_ok
        : room == 0 && bytes.empty();
    int status = 0;
    const bool reaped = child > 0 && waitpid(child, &status, 0) == child;
    expect(c.name, ret == c.expected && output_ok && reaped && status == 0, 1);
    unlink(socket_path);
  }
  cleanup();
}

// Struct output uses either MIG inline bytes or the caller's out-of-line buffer.
static void fairplay_replies() {
  const auto conn = ask_port(2862, mig::Kobj::kIoObject, service_node("FairPlayIOKit"), std::string(4, 0));
  expect("open FairPlay output fixture", conn != ~0ull, 1);
  if (conn == ~0ull) return;
  auto call = [&](uint32_t selector, uint32_t inline_room, uint64_t addr, uint64_t room, std::string* reply) {
    std::string req;
    put32(req, selector);
    req.append(24, 0);  // no scalars, inline bytes or out-of-line input
    put32(req, inline_room);
    put32(req, 0);
    put64(req, addr);
    put64(req, room);
    return ask(2865, conn, req, reply, mig::Kobj::kIoConnect);
  };
  std::string reply;
  expect("FairPlay inline identity", call(22, fairplay::kIdentitySize, 0, 0, &reply), 0);
  const std::string identity = inbandFrom(reply);
  expect("FairPlay inline identity size", identity.size(), fairplay::kIdentitySize);
  std::vector<uint8_t> output(8192, 0xa5);
  trap::output = output.data();
  trap::output_size = output.size();
  const uint64_t addr = reinterpret_cast<uint64_t>(output.data());
  expect("FairPlay OOL identity with no inline room", call(22, 0, addr, output.size(), &reply), 0);
  std::string want;
  put32(want, 0);  // no inline bytes
  put32(want, 0);  // no scalars
  put64(want, fairplay::kIdentitySize);
  expect("FairPlay OOL written length", reply == want, 1);
  expect("FairPlay inline and OOL bytes agree", identity.size() == fairplay::kIdentitySize &&
         !memcmp(output.data(), identity.data(), identity.size()), 1);
  expect("FairPlay does not overwrite OOL tail", output[fairplay::kIdentitySize], 0xa5);
  expect("FairPlay short OOL capacity", call(22, 0, addr, fairplay::kStatusWordSize - 1, &reply),
         static_cast<int32_t>(fairplay::kIOReturnNoSpace));
  expect("FairPlay invalid OOL destination", call(22, 0, 1, output.size(), &reply),
         static_cast<int32_t>(fairplay::kIOReturnBadArgument));
  expect("FairPlay empty OOL output", call(0, 0, addr, output.size(), &reply), 0);
  expect("FairPlay empty reply", reply == std::string(16, 0), 1);
  trap::output = nullptr;
  trap::output_size = 0;
}

// Threads that look services up and open them all at once, from the process's first call on, which
// loads the registry: each gets its own iterator and its own connection, to the service it asked for.
static constexpr int kThreads = 8, kRounds = 4000;
static std::atomic<int> g_ready{0}, g_wrong_match{0}, g_wrong_connection{0};
static void* use_services(void* arg) {
  const uint64_t node = reinterpret_cast<uintptr_t>(arg) & 1;  // the root or the service
  std::string match, type;
  putCStr(match, "<dict><key>IOProviderClass</key><string>TestService</string></dict>");
  put32(type, 0);
  g_ready.fetch_add(1);
  while (g_ready.load() < kThreads) {}
  for (int i = 0; i < kRounds; ++i) {
    const uint64_t iter = ask_port(2804, mig::Kobj::kIoObject, 0, match);  // io_service_get_matching_services
    if (ask_port(2802, mig::Kobj::kIoIterator, iter) != 1) ++g_wrong_match;  // io_iterator_next
    const uint64_t conn = ask_port(2862, mig::Kobj::kIoObject, node, type);  // io_service_open_extended
    if (ask_port(2817, mig::Kobj::kIoConnect, conn) != node) ++g_wrong_connection;  // io_connect_get_service
  }
  return nullptr;
}

static void test_swap() {
  using Result = gpulink::SwapResult;
  auto check = [](bool ready, bool shown, bool copy, bool signaled, Result want, int calls) {
    int order = 0;
    auto got = gpulink::run_swap(
        [&] { order = order * 10 + 1; return ready; },
        [&](uint64_t* copied) {
          order = order * 10 + 2;
          *copied = copy;
          return shown;
        },
        [&] { order = order * 10 + 3; return signaled; });
    expect("swap result", static_cast<int32_t>(got), static_cast<int32_t>(want));
    expect("swap call order", order, calls);
  };
  check(false, true, true, true, Result::WaitFailed, 1);
  check(true, false, true, true, Result::Panel, 12);
  check(true, true, false, true, Result::Held, 12);
  check(true, true, true, false, Result::Copied, 123);
  check(true, true, true, true, Result::Released, 123);
  const auto released = static_cast<uint64_t>(Result::Released);
  expect("lost swap reply cannot authorize panel read",
         gpulink::swap_reply(false, released) == Result::Unconfirmed, 1);
  expect("missing swap result", gpulink::swap_reply(true, 0) == Result::Unconfirmed, 1);
  expect("invalid swap result", gpulink::swap_reply(true, released + 2) == Result::Unconfirmed, 1);
  for (uint64_t value = 1; value <= released; ++value)
    expect("acknowledged swap result", gpulink::swap_reply(true, value) == static_cast<Result>(value), 1);
}

int main() {
  fairplay_models();
  test_swap();
  const char* tmp = getenv("TMPDIR");
  if (!tmp || !*tmp) tmp = access("/data/local/tmp", W_OK) == 0 ? "/data/local/tmp" : "/tmp";
  char root[path::kMax];
  snprintf(root, sizeof root, "%s/iokittest.XXXXXX", tmp);
  if (!mkdtemp(root)) {
    perror("mkdtemp");
    return 2;
  }
  char dir[path::kMax], file[path::kMax];
  snprintf(dir, sizeof dir, "%s/System/Library/Caches/idroid", root);
  std::string mk = std::string("mkdir -p ") + dir + " " + root + "/private/var";
  if (system(mk.c_str()) != 0) {
    fprintf(stderr, "mkdir -p failed\n");
    return 2;
  }
  snprintf(file, sizeof file, "%s/registry.bin", dir);

  // A property fixture, desktop HID services, framebuffer, Camera2 bridge, battery,
  // AppleARMPE, and DeviceTree root, in registry iterator order.
  Val service = Val::dictOf({
      {"name", Val("chosen")},
      {"class", Val("TestService")},
      {"chain", Val::arrOf({Val("TestService"), Val("IOService"), Val("IORegistryEntry"), Val("OSObject")})},
      {"id", Val(2)},
      {"planes", Val(1)},
      {"props", Val::dictOf({
          {"display-scale", Val::data(std::string("\x03\0\0\0", 4))},
          {"Numeric", Val(100)},
          {"Flag", Val(true)},
          {"Text", Val("hello")},
          {"Blob", Val::data(std::string("\x01\x02", 2))},
      })},
      {"children", Val::arrOf({})},
  });
  Val fb = Val::dictOf({
      {"name", Val("disp0")},
      {"class", Val("IOMobileFramebufferShim")},
      {"chain", Val::arrOf({Val("IOMobileFramebufferShim"), Val("IOService"), Val("IORegistryEntry"), Val("OSObject")})},
      {"id", Val(7)},
      {"planes", Val(1)},
      {"props", Val::dictOf({})},
      {"children", Val::arrOf({})},
  });
  Val camera = Val::dictOf({
      {"name", Val("iDroidCamera")}, {"class", Val("AppleCamera")}, {"id", Val(5)},
      {"chain", Val::arrOf({Val("AppleCamera"), Val("IOService")})},
  });
  Val accelerator = Val::dictOf({
      {"name", Val("RgfxAccelerator")}, {"class", Val("RgfxAccelerator")}, {"id", Val(6)}, {"planes", Val(1)},
      {"chain", Val::arrOf({Val("RgfxAccelerator"), Val(gpu::kServiceClass), Val("IOService")})},
  });
  Val powerSource = Val::dictOf({
      {"name", Val("AppleSmartBattery")}, {"class", Val("AppleSmartBattery")}, {"id", Val(7)},
      {"planes", Val(1)},
      {"chain", Val::arrOf({Val("AppleSmartBattery"), Val("IOPMPowerSource"), Val("IOService")})},
      {"props", Val::dictOf({})},
      {"children", Val::arrOf({})},
  });
  Val platform = Val::dictOf({
      {"name", Val("D27AP")},
      {"class", Val("AppleARMPE")},
      {"chain", Val::arrOf({Val("AppleARMPE"), Val("IOPlatformExpert"), Val("IOService"),
                            Val("IORegistryEntry"), Val("OSObject")})},
      {"id", Val(8)},
      {"planes", Val(1)},
      {"props", Val::dictOf({
          {"IOPlatformSerialNumber", Val("F2LXJ0NN0D27")},
          {"IOPlatformUUID", Val("6B0E3C9A-1D27-4F2A-9C11-D27A00000001")},
          {"model", Val::data(std::string("iPhone14,7\0", 11))},
          {"compatible", Val::data(std::string("D27AP\0iPhone14,7\0AppleARM\0", 26))},
      })},
      {"children", Val::arrOf({})},
  });
  Val dtRoot = Val::dictOf({
      {"name", Val("device-tree")},
      {"class", Val("IOService")},
      {"chain", Val::arrOf({Val("IOService"), Val("IORegistryEntry"), Val("OSObject")})},
      {"id", Val(9)},
      {"planes", Val(2)},
      {"props", Val::dictOf({
          {"name", Val::data(std::string("device-tree\0", 12))},
      })},
      {"children", Val::arrOf({})},
  });
  auto serviceNode = [](const char* name, int id, Val props) {
    return Val::dictOf({{"name", Val(name)}, {"class", Val(name)}, {"id", Val(id)}, {"planes", Val(1)},
                        {"chain", Val::arrOf({Val(name), Val("IOService")})}, {"props", std::move(props)}});
  };
  Val rootVal = Val::dictOf({
      {"name", Val("Root")},
      {"class", Val("IORegistryEntry")},
      {"chain", Val::arrOf({Val("IORegistryEntry"), Val("OSObject")})},
      {"id", Val(1)},
      {"planes", Val(3)},
      {"props", Val::dictOf({})},
      // Force the first service and its queried properties past a full read chunk.
      {"padding", Val::data(std::string(65536, 'p'))},
      {"children", Val::arrOf({service, hid_node("pointer", 3, 1, 2), hid_node("touchscreen", 4, 0xD, 4),
                              fb, camera, accelerator, powerSource, platform, dtRoot,
                              serviceNode("AppleM2ScalerCSCDriver", 10, Val::dictOf({})),
                              serviceNode("AppleKeyStore", 11, Val::dictOf({})),
                              serviceNode("IOMedia", 12, Val::dictOf({{"Size", Val(1)}})),
                              serviceNode("AppleAPFSVolume", 13, Val::dictOf({{"Size", Val(2)}})),
                              serviceNode("AppleARMBacklight", 14, Val::dictOf({})),
                              serviceNode("IOSurfaceRoot", 15, Val::dictOf({})),
                              serviceNode("FairPlayIOKit", 16, Val::dictOf({}))})},
  });
  shm::init();
  iokit::init();
  path::set_root(root);

  auto write_registry = [&](const std::string& bytes) {
    FILE* f = fopen(file, "wb");
    if (!f) return false;
    size_t written = fwrite(bytes.data(), 1, bytes.size(), f);
    return fclose(f) == 0 && written == bytes.size();
  };
  // A registry from another writer may refer to a previously decoded
  // dictionary. Object 0 is the root, 1 the first key and 2 its value.
  pid_t reader = fork();
  if (reader == 0) {
    std::string ref("\xd3\0\0\0", 4);
    encode(Val::dictOf({{"seed", Val::dictOf({{"Flag", Val(true)}})}, {"props", Val(false)}}), true, ref);
    ref.resize(ref.size() - 4);
    put32(ref, 0x8c000002);
    if (!write_registry(ref)) _exit(2);
    std::string key, value;
    putCStr(key, "Flag");
    put32(key, 16);
    _exit(ask(2812, 0, key, &value) == 0 && value.size() >= 8 &&
          value.substr(4, 4) == std::string("Yes\0", 4) ? 0 : 1);
  }
  int result = 0;
  expect("registry with a referenced property dictionary",
         reader > 0 && waitpid(reader, &result, 0) == reader && result == 0, 1);

  std::string registry("\xd3\0\0\0", 4);
  encode(rootVal, true, registry);
  // Start each GPU mode before its first registry load, with only the platform
  // fixture. The production code, not the fixture accelerator above, publishes
  // the renderer that EAGL discovers before a video layer can be submitted.
  std::string discovery("\xd3\0\0\0", 4);
  encode(Val::dictOf({
      {"name", Val("Root")}, {"class", Val("IOResources")}, {"planes", Val(1)},
      {"children", Val::arrOf({platform})},
  }), true, discovery);
  if (!write_registry(discovery)) return 2;
  for (int mode : {0, 1, 2}) {
    pid_t child = fork();
    if (child == 0) {
      gpu::available = mode != 0;
      gpu::excluded = mode == 2;
      std::string match;
      putCStr(match, "<dict><key>IOProviderClass</key><string>IOAcceleratorES</string></dict>");
      const auto iter = ask_port(2804, mig::Kobj::kIoObject, 0, match);
      const auto node = ask_port(2802, mig::Kobj::kIoIterator, iter);
      if (mode != 1) _exit(node == ~0ull ? 0 : 1);
      if (node == ~0ull) _exit(1);
      for (const auto& [key, want] : {
               std::pair{"IOGLESBundleName", "AppleMetalGLRenderer"},
               std::pair{"IOGLESMetalBundleName", "AppleMetalGLRenderer"},
               std::pair{"MetalPluginName", "reims-graphics"},
               std::pair{"MetalPluginClassName", "RgfxMetalDevice"},
               std::pair{"IOGLESDefaultUseMetal", "Yes"},
           }) {
        std::string request, reply;
        putCStr(request, key);
        put32(request, 64);
        if (ask(2812, static_cast<uint32_t>(node), request, &reply) != 0 ||
            inbandFrom(reply) != std::string(want, strlen(want) + 1)) {
          fprintf(stderr, "GLES discovery: missing or incorrect %s\n", key);
          _exit(1);
        }
      }
      // CF property clients need a boolean, not the bytes/string "Yes".
      std::string key, xml;
      putCStr(key, "IOGLESDefaultUseMetal");
      if (ask(2805, static_cast<uint32_t>(node), key, nullptr, mig::Kobj::kIoObject, nullptr, &xml) != 0 ||
          xml.find("<true/>") == std::string::npos) {
        fprintf(stderr, "GLES discovery: Metal selection is not a boolean\n");
        _exit(1);
      }
      _exit(0);
    }
    int status = 0;
    const char* label = mode == 0 ? "no virtual renderer without GPU" :
                        mode == 1 ? "GLES-to-Metal properties" : "excluded process has no virtual renderer";
    expect(label, child > 0 && waitpid(child, &status, 0) == child && status == 0, 1);
  }
  if (!write_registry(registry)) {
    fprintf(stderr, "cannot write %s\n", file);
    return 2;
  }

  // The registry loads once per process. Check the camera's class chain on
  // separate boots, including a GPU available only to wallpaper providers.
  std::string cameraClass;
  putCStr(cameraClass, "AppleCamera");
  constexpr int32_t notFound = static_cast<int32_t>(0xe00002f0);
  for (bool excluded : {false, true}) {
    pid_t child = fork();
    if (child == 0) {
      gpu::available = true;
      gpu::excluded = excluded;
      _exit(ask(2860, 0, cameraClass) == (excluded ? notFound : 0) ? 0 : 1);
    }
    int status = 0;
    expect(excluded ? "camera excluded" : "camera accelerated",
           child > 0 && waitpid(child, &status, 0) == child && status == 0, 1);
  }

  // Run before the parent's first IOKit call so these threads race on load().
  pthread_t threads[kThreads];
  for (int i = 0; i < kThreads; ++i)
    pthread_create(&threads[i], nullptr, use_services, reinterpret_cast<void*>(static_cast<uintptr_t>(i)));
  for (pthread_t t : threads) pthread_join(t, nullptr);
  expect("threads at once: matches of another's iterator", g_wrong_match.load(), 0);
  expect("threads at once: connections to another's service", g_wrong_connection.load(), 0);

  // Real io_registry_entry_set_properties decoding: fixed-point integers alone reach
  // hostlink. Use a mapped guest-range address rather than a host-heap OOL pointer.
  {
    std::string match;
    putCStr(match, "<dict><key>IOProviderClass</key><string>AppleARMBacklight</string></dict>");
    std::vector<uint32_t> ports;
    expect("match backlight", ask(2873, 0, match, nullptr, mig::Kobj::kIoMain, &ports), 0);
    expect("backlight found", !ports.empty(), 1);
    void* memory = mmap(reinterpret_cast<void*>(vm::kAllocHint), vm::kPage,
                        PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    expect("backlight OOL mapped in guest range",
           memory != MAP_FAILED && vm::range_in_guest(reinterpret_cast<uint64_t>(memory), vm::kPage), 1);
    if (!ports.empty() && memory != MAP_FAILED && vm::range_in_guest(reinterpret_cast<uint64_t>(memory), vm::kPage)) {
      auto publish = [&](const Val& value, uint32_t node) {
        std::string data("\xd3\0\0\0", 4);
        encode(Val::dictOf({{"DisplayBrightnessSliderPosition", value}}), true, data);
        memcpy(memory, data.data(), data.size());
        uint8_t body[20] = {};
        const uint32_t count = 1, size = static_cast<uint32_t>(data.size());
        const uint64_t addr = reinterpret_cast<uint64_t>(memory);
        memcpy(body, &count, 4);
        memcpy(body + 4, &addr, 8);
        body[15] = 1;
        memcpy(body + 16, &size, 4);
        mig::Request rq{};
        rq.id = 2828;
        rq.bits = 0x80000000u;
        rq.size = 44;
        rq.body = body;
        rq.kobj_data = node;
        mig::ReplySpec out;
        expect("backlight property reply", iokit::serve(mig::Kobj::kIoObject, rq, out) && out.ret == 0, 1);
      };
      const uint32_t node = ports[0] - 0x4000;
      for (int slider : {0, 32768, 65536}) {
        const uint32_t before = g_brightness_calls;
        publish(Val(slider), node);
        expect("integer slider publishes once", g_brightness_calls, before + 1);
        expect("slider retains 16.16 precision", g_brightness_slider, slider);
      }
      const uint32_t before = g_brightness_calls;
      for (const Val& bad : {Val(65537), Val(-1), Val("0.5"), Val(true)}) publish(bad, node);
      publish(Val(16384), 0);  // A non-backlight service does not own brightness.
      expect("invalid or unrelated properties do not publish", g_brightness_calls, before);
    }
    if (memory != MAP_FAILED) munmap(memory, vm::kPage);
  }

  expect("camera without GPU", ask(2860, 0, cameraClass), notFound);

  std::string payload;
  // io_registry_entry_get_property_bytes (2812): a bool is "Yes"/"No", as XNU's
  // is_io_registry_entry_get_property_bytes makes it; a missing property is
  // kIOReturnNoResources; a buffer too small is kIOReturnIPCError, with nothing copied.
  std::string flag;
  putCStr(flag, "Flag");
  put32(flag, 16);
  expect("get_property_bytes bool", ask(2812, 1, flag, &payload), 0);
  if (payload.size() < 4 || u32At(payload, 0) != 4 || payload.substr(4, 4) != std::string("Yes\0", 4)) {
    printf("FAIL get_property_bytes bool: the payload is not Yes\\0\n");
    ++failures;
  }
  std::string scale;
  putCStr(scale, "display-scale");
  put32(scale, 4);
  expect("chosen display-scale", ask(2812, 1, scale, &payload), 0);
  if (payload.size() < 8 || u32At(payload, 0) != 4 || u32At(payload, 4) != 2) {
    printf("FAIL chosen display-scale: expected 2x\n");
    ++failures;
  }
  std::string miss;
  putCStr(miss, "Missing");
  put32(miss, 16);
  expect("get_property_bytes missing", ask(2812, 1, miss), kIOReturnNoResources);
  std::string text;
  putCStr(text, "Text");
  put32(text, 2);
  expect("get_property_bytes short buffer", ask(2812, 1, text), kIOReturnIPCError);

  test_touch_startup();
  gpu_replies();
  fairplay_replies();
  fairplay_relay(root);
  test_method_fallbacks(root);

  // Battery interest registration must succeed when the battery link is enabled even
  // before the first reading arrives (late host connection after wait_for_report timeout).
  {
    std::string interest;
    const char kType[] = "IOGeneralInterest";
    const uint32_t size = sizeof(kType);  // includes NUL
    const uint32_t padded = (size + 3) & ~3u;
    put32(interest, 0);
    put32(interest, size);
    interest.append(kType, size);
    interest.append(padded - size, '\0');
    put32(interest, 1);  // ref count
    put32(interest, 0x12345678);
    put32(interest, 0);

    std::string matchBattery;
    putCStr(matchBattery, "<dict><key>IOProviderClass</key><string>IOPMPowerSource</string></dict>");
    const uint64_t biter = ask_port(2804, mig::Kobj::kIoObject, 0, matchBattery);
    const uint64_t bnode = ask_port(2802, mig::Kobj::kIoIterator, biter);
    expect("battery node found", bnode != ~0ull, 1);

    mig::Request rq{};
    rq.id = 2869;  // io_service_add_interest_notification_64
    rq.kobj_data = bnode;
    rq.nports = 1;
    rq.ports[0] = 0x100;
    rq.data = reinterpret_cast<const uint8_t*>(interest.data());
    rq.data_size = static_cast<uint32_t>(interest.size());

    battery::g_enabled = false;
    battery::g_interest_calls = 0;
    mig::ReplySpec outDisabled;
    expect("battery interest disabled without report",
           iokit::serve(mig::Kobj::kIoObject, rq, outDisabled) && outDisabled.ret == 0 &&
               outDisabled.reply_notifier == 0 && battery::g_interest_calls == 0, 1);

    battery::g_enabled = true;
    battery::g_interest_calls = 0;
    mig::ReplySpec outEnabled;
    expect("battery interest enabled before first report",
           iokit::serve(mig::Kobj::kIoObject, rq, outEnabled) && outEnabled.ret == 0 &&
               outEnabled.reply_notifier == 0xBEEF && battery::g_interest_calls == 1, 1);
  }

  // macOS SwapEnd hardware cursor extraction with default panel geometry (g_panel_width/height == 0).
  memset(g_fake_cursor_bgra, 0, sizeof g_fake_cursor_bgra);
  g_fake_cursor_bgra[0] = 0x11;  // B
  g_fake_cursor_bgra[1] = 0x22;  // G
  g_fake_cursor_bgra[2] = 0x33;  // R
  g_fake_cursor_bgra[3] = 0x44;  // A
  g_test_mac = true;
  iokit::g_panel_width = 0;
  iokit::g_panel_height = 0;

  auto fb_opened = hid_request(2862, mig::Kobj::kIoObject, 4, 0);
  uint64_t fb_conn = 0;
  expect("open IOMobileFramebufferShim",
         (!fb_opened.ret && fb_opened.ports.size() == 1 &&
          ipc::kobject_of(fb_opened.ports[0], &fb_conn) != mig::Kobj::kNone) ? 0 : 1,
         0);

  auto sendSwap = [&](const uint32_t ids[5], const int32_t dst[4], uint32_t mask, bool newer = false) {
    std::string inband(newer ? 0x830 : 0x2d0, '\0');
    memcpy(&inband[newer ? 0xd8 : 0x98], ids, 20);
    memcpy(&inband[newer ? 0x15c : 0x11c], dst, 16);
    memcpy(&inband[newer ? 0x18c : 0x14c], &mask, 4);
    std::string req;
    put32(req, 5);  // SwapEnd
    put32(req, 0);  // 0 input scalars
    put32(req, static_cast<uint32_t>(inband.size()));
    req.append(inband);
    while (req.size() & 3) req.push_back(0);
    put64(req, 0);  // ool_in
    put64(req, 0);  // ool_in_size
    put32(req, 0);  // inband_out
    put32(req, 0);  // scalar_out
    put64(req, 0);  // ool_addr
    put64(req, 0);  // ool_out
    return ask(2865, static_cast<uint32_t>(fb_conn), req, nullptr, mig::Kobj::kIoConnect);
  };

  const uint32_t c_ids[5] = {1, 0, 9, 0, 0};
  const int32_t c_dst1[4] = {100, 200, 128, 128};
  expect("SwapEnd cursor-only (no --panel)", sendSwap(c_ids, c_dst1, 2), 0);
  expect("cursor-only swap skipped present", g_changed_calls, 0);
  expect("cursor_image called once", g_cursor_rec.img_calls, 1);
  expect("cursor width", static_cast<int32_t>(g_cursor_rec.img_w), 128);
  expect("cursor pixel BGRA->RGBA",
         (g_cursor_rec.img_px0[0] == 0x33 && g_cursor_rec.img_px0[1] == 0x22 &&
          g_cursor_rec.img_px0[2] == 0x11 && g_cursor_rec.img_px0[3] == 0x44) ? 1 : 0,
         1);
  expect("cursor_pos x", g_cursor_rec.x, 100);
  expect("cursor_pos y", g_cursor_rec.y, 200);
  expect("cursor_pos fallback panel width", static_cast<int32_t>(g_cursor_rec.pw), 1170);
  expect("cursor_pos visible", g_cursor_rec.visible ? 1 : 0, 1);

  const uint32_t d_ids[5] = {2, 7, 0, 0, 0};
  const int32_t zero_dst[4] = {0, 0, 0, 0};
  expect("SwapEnd desktop-only preserves cursor", sendSwap(d_ids, zero_dst, 1), 0);
  expect("desktop swap ran present", g_changed_calls, 1);
  expect("cursor still visible after desktop swap", g_cursor_rec.visible ? 1 : 0, 1);

  const uint32_t move_ids[5] = {3, 7, 9, 0, 0};
  const int32_t c_dst2[4] = {120, 210, 128, 128};
  expect("SwapEnd cursor move with retained desktop ID", sendSwap(move_ids, c_dst2, 2), 0);
  expect("cursor move did not re-present desktop", g_changed_calls, 1);
  expect("cursor_image hashed skip", g_cursor_rec.img_calls, 1);
  expect("cursor_pos updated x", g_cursor_rec.x, 120);

  const uint32_t both_ids[5] = {4, 7, 9, 0, 0};
  expect("SwapEnd desktop and cursor", sendSwap(both_ids, c_dst1, 3), 0);
  expect("combined swap presented desktop", g_changed_calls, 2);
  expect("combined swap moved cursor", g_cursor_rec.x, 100);

  const uint32_t h_ids[5] = {5, 7, 0, 0, 0};
  expect("SwapEnd cursor hide", sendSwap(h_ids, zero_dst, 2), 0);
  expect("cursor hide did not re-present desktop", g_changed_calls, 2);
  expect("cursor hidden", g_cursor_rec.visible ? 1 : 0, 0);
  expect("27.3 cursor-only with desktop ID", sendSwap(move_ids, c_dst2, 2, true), 0);
  expect("27.3 cursor did not present desktop", g_changed_calls, 2);
  expect("27.3 cursor visible", g_cursor_rec.visible, 1);
  expect("27.3 cursor x", g_cursor_rec.x, 120);
  expect("27.3 desktop and cursor", sendSwap(both_ids, c_dst1, 3, true), 0);
  expect("27.3 desktop presented", g_changed_calls, 3);
  expect("27.3 cursor moved with desktop", g_cursor_rec.x, 100);
  g_test_mac = false;

  // IOPlatformExpertDevice matching & serial number exposure (libMobileGestalt / AboutSettings).
  auto checkStr = [&](const char* what, const std::string& got, const std::string& want) {
    if (got != want) {
      printf("FAIL %s: got '%s', want '%s'\n", what, got.c_str(), want.c_str());
      ++failures;
    } else {
      printf("ok   %s\n", what);
    }
  };
  auto propBytes = [&](uint32_t node, const char* key) {
    std::string req, pl;
    putCStr(req, key);
    put32(req, 128);
    if (ask(2812, node, req, &pl) != 0) return std::string();
    return inbandFrom(pl);
  };
  auto propXml = [&](uint32_t node, const char* key) {
    std::string req, ool;
    putCStr(req, key);
    if (ask(2805, node, req, nullptr, mig::Kobj::kIoObject, nullptr, &ool) != 0) return std::string();
    while (!ool.empty() && ool.back() == 0) ool.pop_back();
    return ool;
  };

  std::vector<uint32_t> ports;
  std::string matchPed;
  putCStr(matchPed, "<dict><key>IOProviderClass</key><string>IOPlatformExpertDevice</string></dict>");
  expect("match IOPlatformExpertDevice", ask(2873, 0, matchPed, nullptr, mig::Kobj::kIoMain, &ports), 0);
  uint32_t pedNode = (!ports.empty() && ports[0] >= 0x4000) ? (ports[0] - 0x4000) : 0;
  expect("IOPlatformExpertDevice found", pedNode != 0 ? 1 : 0, 1);
  expect("IOService:/ resolves to platform expert", service_node("") == pedNode, 1);
  const auto media = propBytes(service_node("IOMedia"), "Size");
  expect("APFS volume and media report the same size",
         media.size() == 8 && media == propBytes(service_node("AppleAPFSVolume"), "Size"), 1);

  expect("IOPlatformExpertDevice class", ask(2800, pedNode, "", &payload), 0);
  checkStr("IOPlatformExpertDevice class name", cstrFrom(payload), "IOPlatformExpertDevice");
  std::string supReq;
  putCStr(supReq, "IOPlatformExpertDevice");
  expect("IOPlatformExpertDevice superclass", ask(2860, 0, supReq, &payload, mig::Kobj::kIoMain), 0);
  checkStr("IOPlatformExpertDevice superclass name", cstrFrom(payload), "IOService");

  // IODeviceTree:/ and IOService:/IOPlatformExpertDevice both resolve to IOPlatformExpertDevice.
  std::string dtPathReq, svcPedPathReq, svcArmPathReq;
  putCStr(dtPathReq, "IODeviceTree:/");
  expect("from_path IODeviceTree:/", ask(2809, 0, dtPathReq, nullptr, mig::Kobj::kIoMain, &ports), 0);
  expect("IODeviceTree:/ == IOPlatformExpertDevice", (!ports.empty() && ports[0] == 0x4000 + pedNode) ? 1 : 0, 1);

  putCStr(svcPedPathReq, "IOService:/IOPlatformExpertDevice");
  expect("from_path IOService:/IOPlatformExpertDevice",
         ask(2809, 0, svcPedPathReq, nullptr, mig::Kobj::kIoMain, &ports), 0);
  expect("IOService:/IOPlatformExpertDevice == IOPlatformExpertDevice",
         (!ports.empty() && ports[0] == 0x4000 + pedNode) ? 1 : 0, 1);

  putCStr(svcArmPathReq, "IOService:/D27AP");
  expect("from_path IOService:/D27AP", ask(2809, 0, svcArmPathReq, nullptr, mig::Kobj::kIoMain, &ports), 0);
  uint32_t armNode = (!ports.empty() && ports[0] >= 0x4000) ? (ports[0] - 0x4000) : 0;
  expect("IOService:/D27AP found", armNode != 0 ? 1 : 0, 1);

  checkStr("default IOPlatformSerialNumber XML", propXml(pedNode, "IOPlatformSerialNumber"),
           "<string>F2LXJ0NN0D27</string>");
  checkStr("default serial-number bytes", propBytes(pedNode, "serial-number"),
           std::string("F2LXJ0NN0D27\0", 13));
  checkStr("IOPlatformUUID copied to IOPlatformExpertDevice", propXml(pedNode, "IOPlatformUUID"),
           "<string>6B0E3C9A-1D27-4F2A-9C11-D27A00000001</string>");

  // Recursive downward property search from Root (kIORegistryIterateRecursively = 1).
  auto askRec = [&](uint32_t node, const char* plane, const char* key, std::string* ool) {
    std::string req;
    putCStr(req, plane);
    putCStr(req, key);
    put32(req, 1);
    int32_t ret = ask(2855, node, req, nullptr, mig::Kobj::kIoObject, nullptr, ool);
    if (ool)
      while (!ool->empty() && ool->back() == 0) ool->pop_back();
    return ret;
  };
  std::string recOol;
  expect("recursive downward IOPlatformSerialNumber",
         askRec(0, "IOService", "IOPlatformSerialNumber", &recOol), 0);
  checkStr("recursive IOPlatformSerialNumber value", recOol, "<string>F2LXJ0NN0D27</string>");
  expect("recursive downward IODeviceTree serial-number",
         askRec(0, "IODeviceTree", "serial-number", &recOol), 0);
  expect("recursive downward IODeviceTree skips IOService-only child",
         askRec(0, "IODeviceTree", "Text", &recOol), kIOReturnNotFound);
  // Empty or unknown planes must not descend into children, while still checking the start entry.
  expect("recursive empty plane does not descend",
         askRec(0, "", "IOPlatformSerialNumber", &recOol), kIOReturnNotFound);
  expect("recursive unknown plane does not descend",
         askRec(0, "UnknownPlane", "IOPlatformSerialNumber", &recOol), kIOReturnNotFound);
  expect("recursive empty plane still checks start entry",
         askRec(pedNode, "", "IOPlatformSerialNumber", &recOol), 0);
  checkStr("recursive empty plane start entry value", recOol, "<string>F2LXJ0NN0D27</string>");
  expect("recursive unknown plane still checks start entry",
         askRec(pedNode, "UnknownPlane", "IOPlatformSerialNumber", &recOol), 0);
  checkStr("recursive unknown plane start entry value", recOol, "<string>F2LXJ0NN0D27</string>");

  // Custom serial override (--serial) updates both IOPlatformExpertDevice and AppleARMPE.
  iokit::set_serial("C02CUSTOM987");
  checkStr("override IOPlatformSerialNumber on IOPlatformExpertDevice",
           propXml(pedNode, "IOPlatformSerialNumber"), "<string>C02CUSTOM987</string>");
  checkStr("override serial-number on IOPlatformExpertDevice",
           propBytes(pedNode, "serial-number"), std::string("C02CUSTOM987\0", 13));
  checkStr("override IOPlatformSerialNumber on AppleARMPE",
           propXml(armNode, "IOPlatformSerialNumber"), "<string>C02CUSTOM987</string>");

  // Clearing the override restores the registry's default serial number.
  iokit::set_serial("");
  checkStr("restored default IOPlatformSerialNumber",
           propXml(pedNode, "IOPlatformSerialNumber"), "<string>F2LXJ0NN0D27</string>");

  // IOSurfaceRoot selector 0 surface_props() parsing of IOSurfacePlaneExtendedPixelsOn*.
  {
    std::string matchSurf;
    putCStr(matchSurf, "<dict><key>IOProviderClass</key><string>IOSurfaceRoot</string></dict>");
    const uint64_t siter = ask_port(2804, mig::Kobj::kIoObject, 0, matchSurf);
    const uint64_t snode = ask_port(2802, mig::Kobj::kIoIterator, siter);
    expect("IOSurfaceRoot node found", snode != ~0ull, 1);
    auto surf_opened = hid_request(2862, mig::Kobj::kIoObject, snode, 0);
    uint64_t surf_conn = 0;
    expect("open IOSurfaceRoot",
           (!surf_opened.ret && surf_opened.ports.size() == 1 &&
            ipc::kobject_of(surf_opened.ports[0], &surf_conn) != mig::Kobj::kNone) ? 0 : 1,
           0);

    auto sendSerialized = [&](const std::string& inband) {
      std::string req;
      put32(req, 0);  // selector 0: create
      put32(req, 0);  // 0 input scalars
      put32(req, static_cast<uint32_t>(inband.size()));
      req.append(inband);
      while (req.size() & 3) req.push_back(0);
      put64(req, 0);  // ool_in
      put64(req, 0);  // ool_in_size
      put32(req, 0);  // inband_out
      put32(req, 0);  // scalar_out
      put64(req, 0);  // ool_addr
      put64(req, 0);  // ool_out
      return ask(2865, static_cast<uint32_t>(surf_conn), req, nullptr, mig::Kobj::kIoConnect);
    };
    auto sendCreate = [&](const Val& dict) {
      std::string inband("\xd3\x00\x00\x00", 4);
      encode(dict, true, inband);
      return sendSerialized(inband);
    };

    iosurface::g_surface_create_calls = 0;
    Val valid = Val::dictOf({
        {"IOSurfaceWidth", Val(1216)},
        {"IOSurfaceHeight", Val(2633)},
        {"IOSurfacePixelFormat", Val(0x34323066)},
        {"IOSurfacePlaneInfo", Val::arrOf({
            Val::dictOf({
                {"IOSurfacePlaneWidth", Val(1216)},
                {"IOSurfacePlaneHeight", Val(2633)},
                {"IOSurfacePlaneBytesPerRow", Val(1216)},
                {"IOSurfacePlaneSize", Val(uint64_t{2634} * 1216)},
                {"IOSurfacePlaneBytesPerElement", Val(1)},
                {"IOSurfacePlaneExtendedPixelsOnLeft", Val(2)},
                {"IOSurfacePlaneExtendedPixelsOnRight", Val(3)},
                {"IOSurfacePlaneExtendedPixelsOnTop", Val(4)},
                {"IOSurfacePlaneExtendedPixelsOnBottom", Val(5)},
            }),
            Val::dictOf({
                {"IOSurfacePlaneWidth", Val(608)},
                {"IOSurfacePlaneHeight", Val(1317)},
                {"IOSurfacePlaneBytesPerRow", Val(1216)},
                {"IOSurfacePlaneSize", Val(uint64_t{1317} * 1216)},
                {"IOSurfacePlaneBytesPerElement", Val(2)},
                {"IOSurfacePlaneExtendedPixelsOnBottom", Val(1)},
            }),
        })},
    });
    expect("IOSurface create parses IOSurfacePlaneExtendedPixelsOn*", sendCreate(valid), 0);
    expect("IOSurface create reached iosurface::method", iosurface::g_surface_create_calls, 1);
    const auto& p0 = iosurface::g_last_surface_props.planes[0];
    const auto& p1 = iosurface::g_last_surface_props.planes[1];
    expect("surface_props plane 0 ext left/right/top/bottom",
           (iosurface::g_last_surface_props.plane_count == 2 && p0.ext_left == 2 && p0.ext_right == 3 &&
            p0.ext_top == 4 && p0.ext_bottom == 5 && !p0.has_offset) ? 1 : 0,
           1);
    expect("surface_props plane 1 ext defaults and bottom=1",
           (p1.ext_left == 0 && p1.ext_right == 0 && p1.ext_top == 0 && p1.ext_bottom == 1 && !p1.has_offset) ? 1 : 0,
           1);

    // Explicit IOSurfacePlaneOffset = 0 must set has_offset = true so layout() can distinguish it
    // from an omitted offset (and reject offset = 0 when ext_top > 0).
    Val zero_off = Val::dictOf({
        {"IOSurfaceWidth", Val(64)},
        {"IOSurfaceHeight", Val(32)},
        {"IOSurfacePlaneInfo", Val::arrOf({
            Val::dictOf({
                {"IOSurfacePlaneWidth", Val(64)},
                {"IOSurfacePlaneHeight", Val(32)},
                {"IOSurfacePlaneOffset", Val(0)},
                {"IOSurfacePlaneExtendedPixelsOnTop", Val(4)},
            }),
        })},
    });
    expect("IOSurface create parses explicit IOSurfacePlaneOffset = 0", sendCreate(zero_off), 0);
    const auto& zp = iosurface::g_last_surface_props.planes[0];
    expect("surface_props IOSurfacePlaneOffset = 0 sets has_offset = true",
           (zp.offset == 0 && zp.has_offset && zp.ext_top == 4) ? 1 : 0, 1);

    // Floating-point numbers (f64 and f32, as CoreFoundation/Flutter may serialize) parse cleanly.
    Val flt = Val::dictOf({
        {"IOSurfaceWidth", Val(64)},
        {"IOSurfaceHeight", Val(32)},
        {"IOSurfacePlaneInfo", Val::arrOf({
            Val::dictOf({
                {"IOSurfacePlaneWidth", Val(64)},
                {"IOSurfacePlaneHeight", Val(32)},
                {"IOSurfacePlaneExtendedPixelsOnLeft", Val::f64(6.0)},
                {"IOSurfacePlaneExtendedPixelsOnRight", Val::f64(7.0)},
                {"IOSurfacePlaneExtendedPixelsOnTop", Val::f64(8.0)},
                {"IOSurfacePlaneExtendedPixelsOnBottom", Val::f64(9.0)},
            }),
            Val::dictOf({
                {"IOSurfacePlaneWidth", Val(32)},
                {"IOSurfacePlaneHeight", Val(16)},
                {"IOSurfacePlaneExtendedPixelsOnLeft", Val::f32(10.0f)},
                {"IOSurfacePlaneExtendedPixelsOnRight", Val::f32(11.0f)},
                {"IOSurfacePlaneExtendedPixelsOnTop", Val::f32(12.0f)},
                {"IOSurfacePlaneExtendedPixelsOnBottom", Val::f32(13.0f)},
            }),
        })},
    });
    expect("IOSurface create accepts f64 and f32 extended pixel counts", sendCreate(flt), 0);
    const auto& fp0 = iosurface::g_last_surface_props.planes[0];
    const auto& fp1 = iosurface::g_last_surface_props.planes[1];
    expect("surface_props f64 ext left/right/top/bottom",
           (fp0.ext_left == 6 && fp0.ext_right == 7 && fp0.ext_top == 8 && fp0.ext_bottom == 9) ? 1 : 0, 1);
    expect("surface_props f32 ext left/right/top/bottom",
           (fp1.ext_left == 10 && fp1.ext_right == 11 && fp1.ext_top == 12 && fp1.ext_bottom == 13) ? 1 : 0, 1);

    // Upper-bound INT32_MAX is accepted for both integer and f64 representations.
    Val max_ext = Val::dictOf({
        {"IOSurfaceWidth", Val(64)},
        {"IOSurfaceHeight", Val(32)},
        {"IOSurfacePlaneInfo", Val::arrOf({
            Val::dictOf({
                {"IOSurfacePlaneWidth", Val(64)},
                {"IOSurfacePlaneHeight", Val(32)},
                {"IOSurfacePlaneExtendedPixelsOnLeft", Val(static_cast<uint64_t>(INT32_MAX))},
                {"IOSurfacePlaneExtendedPixelsOnRight", Val::f64(static_cast<double>(INT32_MAX))},
                {"IOSurfacePlaneExtendedPixelsOnTop", Val(static_cast<uint64_t>(INT32_MAX))},
                {"IOSurfacePlaneExtendedPixelsOnBottom", Val::f64(static_cast<double>(INT32_MAX))},
            }),
        })},
    });
    expect("IOSurface create accepts upper-bound INT32_MAX extended pixel counts", sendCreate(max_ext), 0);
    const auto& mp = iosurface::g_last_surface_props.planes[0];
    expect("surface_props INT32_MAX ext left/right/top/bottom",
           (mp.ext_left == static_cast<uint32_t>(INT32_MAX) &&
            mp.ext_right == static_cast<uint32_t>(INT32_MAX) &&
            mp.ext_top == static_cast<uint32_t>(INT32_MAX) &&
            mp.ext_bottom == static_cast<uint32_t>(INT32_MAX)) ? 1 : 0,
           1);

    // Non-number types (kBool, kString) on extended pixel keys and offset default cleanly to 0.
    Val non_num = Val::dictOf({
        {"IOSurfaceWidth", Val(64)},
        {"IOSurfaceHeight", Val(32)},
        {"IOSurfacePlaneInfo", Val::arrOf({
            Val::dictOf({
                {"IOSurfacePlaneWidth", Val(64)},
                {"IOSurfacePlaneHeight", Val(32)},
                {"IOSurfacePlaneOffset", Val("0")},
                {"IOSurfacePlaneExtendedPixelsOnLeft", Val(true)},
                {"IOSurfacePlaneExtendedPixelsOnRight", Val(false)},
                {"IOSurfacePlaneExtendedPixelsOnTop", Val("4")},
                {"IOSurfacePlaneExtendedPixelsOnBottom", Val("bad")},
            }),
        })},
    });
    expect("IOSurface create ignores non-number extended pixel types", sendCreate(non_num), 0);
    const auto& np = iosurface::g_last_surface_props.planes[0];
    expect("surface_props non-number ext and offset default to 0 / has_offset=false",
           (!np.has_offset && np.offset == 0 && np.ext_left == 0 && np.ext_right == 0 &&
            np.ext_top == 0 && np.ext_bottom == 0) ? 1 : 0,
           1);

    // Negative and out-of-range values must be rejected with kIOReturnBadArgument.
    constexpr int32_t kIOReturnBadArgument = static_cast<int32_t>(0xe00002c2);
    const int calls_before = iosurface::g_surface_create_calls;
    const char* ext_keys[4] = {
        "IOSurfacePlaneExtendedPixelsOnLeft",
        "IOSurfacePlaneExtendedPixelsOnRight",
        "IOSurfacePlaneExtendedPixelsOnTop",
        "IOSurfacePlaneExtendedPixelsOnBottom",
    };
    const Val bad_vals[] = {
        Val(static_cast<uint64_t>(-1)),
        Val(uint64_t{0x80000000ull}),
        Val(uint64_t{0x100000000ull}),
        Val(uint64_t{0x100000001ull}),
        Val::f64(-1.0),
        Val::f64(-0.5),
        Val::f64(static_cast<double>(INT32_MAX) + 1.0),
        Val::f64(std::numeric_limits<double>::quiet_NaN()),
        Val::f64(std::numeric_limits<double>::infinity()),
        Val::f64(-std::numeric_limits<double>::infinity()),
        Val::f32(-1.0f),
        Val::f32(-0.5f),
        Val::f32(static_cast<float>(INT32_MAX)),  // rounds up to 2^31 > INT32_MAX
        Val::f32(std::numeric_limits<float>::quiet_NaN()),
        Val::f32(std::numeric_limits<float>::infinity()),
        Val::f32(-std::numeric_limits<float>::infinity()),
    };
    bool all_bad_rejected = true;
    for (const char* k : ext_keys) {
      for (const Val& bv : bad_vals) {
        Val bad = Val::dictOf({
            {"IOSurfaceWidth", Val(64)},
            {"IOSurfaceHeight", Val(32)},
            {"IOSurfacePlaneInfo", Val::arrOf({
                Val::dictOf({
                    {"IOSurfacePlaneWidth", Val(64)},
                    {"IOSurfacePlaneHeight", Val(32)},
                    {k, bv},
                }),
            })},
        });
        if (sendCreate(bad) != kIOReturnBadArgument) all_bad_rejected = false;
      }
    }
    expect("surface_props rejects negative/out-of-range extended pixel counts",
           all_bad_rejected && iosurface::g_surface_create_calls == calls_before ? 1 : 0, 1);

    auto xml = [](const char* margin) {
      return std::string("<dict><key>IOSurfaceWidth</key><real>64.0</real>"
                         "<key>IOSurfacePlaneInfo</key><array><dict>"
                         "<key>IOSurfacePlaneExtendedPixelsOnLeft</key>") + margin +
             "</dict></array></dict>";
    };
    expect("XML real dimensions and margins parse like binary doubles",
           !sendSerialized(xml("<real> 4.0 </real>")) && iosurface::g_last_surface_props.width == 64 &&
               iosurface::g_last_surface_props.planes[0].ext_left == 4, 1);
    expect("XML negative margin rejected", sendSerialized(xml("<real>-0.5</real>")), kIOReturnBadArgument);
    expect("XML malformed real rejected", sendSerialized(xml("<real>4px</real>")), kIOReturnBadArgument);
    expect("XML numeric string stays a string",
           !sendSerialized(xml("<string>4.0</string>")) && !iosurface::g_last_surface_props.planes[0].ext_left, 1);
    const Val compressed = Val::dictOf({
        {"IOSurfacePixelFormat", Val(0x26387630)},
        {"IOSurfacePlaneInfo", Val::arrOf({Val::dictOf({
            {"IOSurfacePlaneExtendedPixelsOnLeft", Val::f64(-1.0)},
        })})},
    });
    expect("invalid compressed border still reaches the IOSurface retry decision",
           !sendCreate(compressed) && iosurface::g_last_surface_props.pixel_format == 0x26387630, 1);
  }

  std::string rm = std::string("rm -rf ") + root;
  system(rm.c_str());

  printf(failures ? "FAILED\n" : "done\n");
  return failures != 0;
}
