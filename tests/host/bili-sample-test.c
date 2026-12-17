// SPDX-License-Identifier: GPL-3.0-or-later
// Host-side fake Objective-C/libdispatch test for guest/video/bili-sample.c.
// Compiled as a separate translation unit alongside the production adapter.

#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct test_class *Class;
typedef const char *SEL;
typedef struct test_method *Method;
typedef void (*IMP)(void);
typedef struct test_object *Object;
typedef unsigned long Renderer;
typedef _Bool (*SwitchFn)(Object, SEL, Renderer);
typedef _Bool (*ChoiceFn)(Object, SEL);

enum { kSampleBuffer = 0, kOffscreen = 3 };

struct test_method { SEL selector, encoding; IMP imp; };
struct test_class { Class super; Method own[2]; int count; };
struct test_object { Object window, marker; Renderer renderer; int retains, releases; };
struct timer_call {
  int calls; unsigned long long when; void *queue, *context; void (*work)(void *);
};

static const char *program_name;
static const char *video_mode;
static const char *missing_class;
static int config_lookups;
static int failures, class_lookups, async_calls, switch_count;
static unsigned long app_state;
static void *async_queue, *async_context;
static void (*async_work)(void *);
static struct timer_call timer;
static Renderer switch_kinds[4];
static int config_present;
static struct test_class player, view_class, config_class, parent, simple_class;
static struct test_method policy, switcher, current, getter;
static struct test_object view, other, window, config, markers[16];
static int marker_count, reenter;
static const void *marker_key;

static void expect(int ok, const char *what) {
  if (!ok) { fprintf(stderr, "FAIL: %s\n", what); failures++; }
}

static void inert_method(void) {}

static _Bool original_switch(Object object, SEL selector, Renderer kind) {
  expect((object == &view || object == &other) && !strcmp(selector, "switchRenderer:"),
         "original switch arguments");
  if (switch_count < 4) switch_kinds[switch_count] = kind;
  switch_count++;
  if (reenter && kind == kOffscreen) {
    reenter = 0;
    ((SwitchFn)switcher.imp)(object, selector, 2);
  }
  return kind == kSampleBuffer;
}

static _Bool original_getter(Object object, SEL selector) {
  expect(object == &config && !strcmp(selector, "enableHwCodec"), "original getter arguments");
  return 1;
}

uintptr_t host_msg_send(void *object, SEL selector) __asm__("_objc_msgSend");
uintptr_t host_msg_send(void *object, SEL selector) {
  if (!strcmp(selector, "new")) {
    if (!object || marker_count >= 16) return 0;
    Object marker = &markers[marker_count++];
    *marker = (struct test_object){.retains = 1};
    return (uintptr_t)marker;
  }
  if (!strcmp(selector, "sharedApplication")) return (uintptr_t)&simple_class;
  if (!strcmp(selector, "applicationState")) return app_state;
  struct test_object *obj = object;
  if (!strcmp(selector, "window")) return (uintptr_t)obj->window;
  if (!strcmp(selector, "getCurrentRenderer")) return obj->renderer;
  if (!strcmp(selector, "retain")) { obj->retains++; return (uintptr_t)obj; }
  if (!strcmp(selector, "release")) { obj->releases++; return 0; }
  expect(0, "unexpected Objective-C selector");
  return 0;
}

Object objc_getAssociatedObject(Object object, const void *key) {
  expect(key == marker_key, "read the same association");
  return object->marker;
}
void objc_setAssociatedObject(Object object, const void *key, Object marker, unsigned long policy) {
  expect(key && policy == 01401, "view retains its marker atomically");
  marker_key = key;
  if (marker) marker->retains++;
  if (object->marker) object->marker->releases++;
  object->marker = marker;
}

const char *getprogname(void) { return program_name; }
char *bili_test_getenv(const char *name) {
  expect(!strcmp(name, "IDROID_BILI_VIDEO"), "only the playback mode is read");
  return (char *)video_mode;
}

Class objc_getClass(const char *name) {
  class_lookups++;
  if (missing_class && !strcmp(name, missing_class)) return NULL;
  if (!strcmp(name, "NSObject")) return &simple_class;
  if (!strcmp(name, "BFCPlayerControllerV2")) return &player;
  if (!strcmp(name, "IJKVideoRenderer")) return &view_class;
  if (!strcmp(name, "IJKMediaConfigParams")) {
    config_lookups++;
    return config_present ? &config_class : NULL;
  }
  if (!strcmp(name, "IJKSampleBufferWrapView") || !strcmp(name, "IJKBGROffscreenWrapView") ||
      !strcmp(name, "UIApplication")) return &simple_class;
  return NULL;
}

SEL sel_registerName(const char *name) { return name; }
Class class_getSuperclass(Class cls) { return cls ? cls->super : NULL; }
const char *method_getTypeEncoding(Method method) { return method ? method->encoding : NULL; }

Method class_getInstanceMethod(Class cls, SEL selector) {
  for (; cls; cls = cls->super)
    for (int i = 0; i < cls->count; i++)
      if (!strcmp(cls->own[i]->selector, selector)) return cls->own[i];
  return NULL;
}

IMP method_setImplementation(Method method, IMP imp) {
  IMP previous = method->imp; method->imp = imp; return previous;
}

unsigned char _dispatch_main_q;
void dispatch_async_f(void *queue, void *context, void (*work)(void *)) {
  async_calls++; async_queue = queue; async_context = context; async_work = work;
}
unsigned long long dispatch_time(unsigned long long base, long long delta) {
  (void)base; return (unsigned long long)delta;
}
void dispatch_after_f(unsigned long long when, void *queue, void *context,
                      void (*work)(void *)) {
  timer = (struct timer_call){timer.calls + 1, when, queue, context, work};
}

static void reset(const char *name) {
  marker_count = reenter = 0;
  program_name = name; class_lookups = 0; switch_count = 0; app_state = 0;
  video_mode = "sample"; config_lookups = 0; missing_class = NULL;
  config_present = 1; timer = (struct timer_call){0}; view = (struct test_object){0};
  config = (struct test_object){0}; parent = (struct test_class){0};
  player = (struct test_class){.own = {&policy}, .count = 1};
  view_class = (struct test_class){.own = {&switcher, &current}, .count = 2};
  config_class = (struct test_class){.own = {&getter}, .count = 1};
  policy = (struct test_method){"forceUseSampleBufferForM1Mac", "B16@0:8", (IMP)inert_method};
  switcher = (struct test_method){"switchRenderer:", "B24@0:8Q16", (IMP)original_switch};
  current = (struct test_method){"getCurrentRenderer", "Q16@0:8", (IMP)inert_method};
  getter = (struct test_method){"enableHwCodec", "B16@0:8", (IMP)original_getter};
}

static int unchanged(void) {
  return policy.imp == (IMP)inert_method && switcher.imp == (IMP)original_switch &&
         current.imp == (IMP)inert_method && getter.imp == (IMP)original_getter;
}
static void inherit(struct test_class *cls, Method method) {
  for (int i = 0; i < cls->count; i++)
    if (cls->own[i] == method) cls->own[i] = cls->own[--cls->count];
  cls->super = &parent;
  parent = (struct test_class){.own = {method}, .count = 1};
}

static void clear_calls(void) { timer = (struct timer_call){0}; switch_count = 0; }
static void configure(void) { if (async_work) async_work(async_context); }
static void reject(const char *what) { configure(); expect(unchanged(), what); }
static _Bool choose_sample_buffer(void) { return ((ChoiceFn)policy.imp)(&view, "forceUseSampleBufferForM1Mac"); }
static _Bool choose_hw_codec(void) { return ((ChoiceFn)getter.imp)(&config, "enableHwCodec"); }
static _Bool switch_to(Object target, Renderer kind) { return ((SwitchFn)switcher.imp)(target, "switchRenderer:", kind); }
static int renderer_installed(void) {
  return policy.imp != (IMP)inert_method && switcher.imp != (IMP)original_switch &&
         current.imp == (IMP)inert_method && choose_sample_buffer();
}

static void test_constructor(void) {
  expect(async_calls == 1 && async_queue == &_dispatch_main_q && !async_context && async_work &&
             class_lookups == 0,
         "constructor defers all Objective-C access to the main queue");
}

static void test_rejections(void) {
  const char *disabled[] = {NULL, "", "off", "software", "sample-software-extra"};
  for (size_t i = 0; i < sizeof disabled / sizeof disabled[0]; ++i) {
    reset("bili-universal"); video_mode = disabled[i]; configure();
    expect(class_lookups == 0 && unchanged(), "absent or invalid mode leaves the player alone");
  }
  reset(NULL); configure();
  expect(class_lookups == 0 && unchanged(), "null process name is ignored");
  reset("bili-universal-extra"); video_mode = "sample-software"; configure();
  expect(class_lookups == 0 && unchanged(), "other process name is ignored");
  const char *required[] = {"BFCPlayerControllerV2", "IJKVideoRenderer",
                            "IJKSampleBufferWrapView", "IJKBGROffscreenWrapView"};
  for (size_t i = 0; i < sizeof required / sizeof required[0]; ++i) {
    reset("bili-universal"); missing_class = required[i]; video_mode = "sample-software";
    reject("missing renderer dependency leaves both policies intact");
    expect(config_lookups == 0, "incompatible player never requests a software decoder");
  }
  struct abi_case { Method method; const char *encoding, *what; } abi[] = {
      {&policy, "B16@0:16", "wrong policy ABI is ignored"},
      {&switcher, "B24@0:8I16", "wrong switchRenderer ABI is ignored"},
      {&current, "Q8@0:8", "wrong getCurrentRenderer ABI is ignored"},
  };
  for (size_t i = 0; i < sizeof abi / sizeof abi[0]; i++) {
    reset("bili-universal"); abi[i].method->encoding = abi[i].encoding;
    reject(abi[i].what);
  }
  reset("bili-universal"); inherit(&player, &policy);
  reject("inherited policy method is ignored");
  reset("bili-universal"); inherit(&view_class, &switcher);
  reject("inherited switchRenderer is ignored");
  reset("bili-universal"); inherit(&view_class, &current);
  reject("inherited getCurrentRenderer is ignored");
}

static void test_decoder_compatibility(void) {
  reset("bili-universal"); video_mode = "sample-software"; configure();
  expect(renderer_installed() && getter.imp != (IMP)original_getter && !choose_hw_codec(),
         "only explicit sample-software selects the software decoder");
  reset("bili-universal"); video_mode = "sample-software"; inherit(&view_class, &current);
  reject("a rejected renderer also leaves the software override off");
  struct decoder_case { int present, inherited; const char *encoding, *what; } cases[] = {
      {0, 0, "B16@0:8", "missing config class leaves decoder and renderer policy unchanged"},
      {1, 1, "B16@0:8", "inherited enableHwCodec leaves decoder and renderer policy unchanged"},
      {1, 0, "B16@0:16", "wrong enableHwCodec ABI leaves decoder and renderer policy unchanged"},
  };
  for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
    reset("bili-universal"); config_present = cases[i].present;
    video_mode = "sample-software";
    if (cases[i].inherited) inherit(&config_class, &getter);
    getter.encoding = cases[i].encoding;
    configure();
    expect(renderer_installed() && getter.imp == (IMP)original_getter, cases[i].what);
  }
}

static void expect_skipped(const char *what, unsigned long state, Object window_ptr,
                           Renderer renderer) {
  view = (struct test_object){.window = window_ptr, .renderer = renderer};
  app_state = state;
  clear_calls();
  expect(switch_to(&view, kSampleBuffer) && timer.calls == 1 && timer.work && view.retains == 1,
         "guard case schedules a retained restore");
  int budget = (state || !window_ptr) ? 4 : 0;
  for (int i = 0; i <= budget; ++i) {
    if (!timer.work || timer.calls != i + 1) break;
    if (i) expect(timer.when == 250000000ULL, "retry after 250 ms");
    timer.work(timer.context);
  }
  expect(timer.calls == budget + 1, "retry only a temporarily unavailable view, at most four times");
  expect(switch_count == 1 && view.retains == 1 && view.releases == 1, what);
}

static void test_success_and_callbacks(void) {
  reset("bili-universal");
  expect(getter.imp == (IMP)original_getter,
         "decoder getter is not installed before deferred setup");
  configure();
  expect(renderer_installed() && config_lookups == 0 &&
             getter.imp == (IMP)original_getter && choose_hw_codec(),
         "sample mode never inspects or changes the decoder");

  view = (struct test_object){.window = &window, .renderer = kSampleBuffer};
  clear_calls();
  expect(!switch_to(&view, kOffscreen) && switch_count == 1 && switch_kinds[0] == kOffscreen &&
             timer.calls == 0 && view.retains == 0 && view.releases == 0,
         "non-sample switch returns original result without retaining or scheduling");

  clear_calls();
  expect(switch_to(&view, kSampleBuffer) && switch_count == 1 && switch_kinds[0] == kSampleBuffer &&
             timer.calls == 1 && timer.when == 950000000ULL &&
             timer.queue == &_dispatch_main_q && timer.context && timer.work &&
             view.retains == 1 && view.releases == 0,
         "sample-buffer switch returns original result and defers a retained restore");
  if (timer.work) timer.work(timer.context);
  expect(switch_count == 3 && switch_kinds[1] == kOffscreen && switch_kinds[2] == kSampleBuffer &&
             timer.calls == 1 && view.retains == 1 && view.releases == 1,
         "foreground restore switches offscreen then sample and balances retains");

  expect_skipped("background restore does not switch", 1, &window, kSampleBuffer);
  expect_skipped("detached restore does not switch", 0, NULL, kSampleBuffer);
  expect_skipped("non-sample renderer restore does not switch", 0, &window, kOffscreen);
}

static void test_transition_overlap(void) {
  reset("bili-universal"); configure();
  view.window = other.window = &window;
  switch_to(&view, kSampleBuffer);
  struct timer_call stale = timer;
  switch_to(&other, kSampleBuffer);
  struct timer_call independent = timer;
  switch_to(&view, kSampleBuffer);
  struct timer_call latest = timer;
  clear_calls();
  stale.work(stale.context);
  expect(!switch_count && !timer.calls && view.releases == 1,
         "a rapid second request supersedes the first even for the same renderer");
  independent.work(independent.context);
  expect(switch_count == 2 && other.releases == 1, "another view restores independently");
  latest.work(latest.context);
  expect(switch_count == 4 && view.retains == 2 && view.releases == 2,
         "only the last request restores this view");

  clear_calls();
  switch_to(&view, kSampleBuffer);
  app_state = 2;
  timer.work(timer.context);
  expect(timer.calls == 2 && switch_count == 1, "inactive at 950 ms waits for the foreground");
  app_state = 0;
  view.window = NULL;
  if (timer.calls == 2) timer.work(timer.context);
  expect(timer.calls == 3 && switch_count == 1, "foreground with detached window still waits");
  view.window = &window;
  if (timer.calls == 3) timer.work(timer.context);
  expect(timer.calls == 3 && switch_count == 3 && view.retains == view.releases,
         "attachment restores once without another renderer request");

  clear_calls();
  switch_to(&view, kSampleBuffer);
  app_state = 1;
  timer.work(timer.context);
  app_state = 0;
  switch_to(&view, kOffscreen);
  if (timer.calls == 2) timer.work(timer.context);
  expect(switch_count == 2 && view.retains == view.releases,
         "a different renderer request cancels pending retries even if the old kind is reported");

  clear_calls();
  switch_to(&view, kSampleBuffer);
  reenter = 1;
  timer.work(timer.context);
  expect(switch_count == 3 && switch_kinds[2] == 2 && view.retains == view.releases,
         "a renderer selected inside the offscreen switch takes precedence");
  clear_calls();
  switch_to(&view, kSampleBuffer);
  missing_class = "NSObject";
  expect(switch_to(&view, kSampleBuffer) && timer.calls == 1,
         "marker allocation failure preserves the switch without another callback");
  timer.work(timer.context);
  expect(switch_count == 2 && view.retains == view.releases,
         "marker failure also invalidates an older request");
  switch_to(&other, kOffscreen);
  for (int i = 0; i < marker_count; ++i)
    expect(markers[i].retains == markers[i].releases, "superseded marker released");
}

int main(void) {
  test_constructor(); test_rejections(); test_decoder_compatibility(); test_success_and_callbacks();
  test_transition_overlap();
  if (failures) { fprintf(stderr, "bili-sample-test: %d failure(s)\n", failures); return 1; }
  puts("bili-sample-test: passed");
  return 0;
}
