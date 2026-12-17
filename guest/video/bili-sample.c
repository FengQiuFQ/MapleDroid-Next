// SPDX-License-Identifier: GPL-3.0-or-later
// Opt-in guest adapter for the iOS Bilibili player. Some builds show
// decoded frames in Picture in Picture but leave the inline player black.
// Select the player's own AVSampleBuffer path at controller setup so that
// foreground playback and Picture in Picture agree on the active renderer.
// The executable, class names and method encoding were checked at runtime.
// Use the public Objective-C runtime ABI without requiring an iOS SDK.
typedef struct objc_class *Class;
typedef struct objc_selector *SEL;
typedef struct objc_method *Method;
typedef void (*IMP)(void);
extern const char *getprogname(void);
extern char *getenv(const char *);
extern int strcmp(const char *, const char *);
extern Class objc_getClass(const char *);
extern SEL sel_registerName(const char *);
extern Method class_getInstanceMethod(Class, SEL);
extern Class class_getSuperclass(Class);
extern const char *method_getTypeEncoding(Method);
extern IMP method_setImplementation(Method, IMP);

typedef struct objc_object *Object;
extern void *malloc(__SIZE_TYPE__);
extern void free(void *);
extern Object objc_getAssociatedObject(Object, const void *);
extern void objc_setAssociatedObject(Object, const void *, Object, unsigned long);
enum { kRetainAtomic = 01401 }; // OBJC_ASSOCIATION_RETAIN in objc/runtime.h
typedef unsigned long Renderer;
typedef _Bool (*Switch)(Object, SEL, Renderer);
extern Object send_object(Object, SEL) __asm__("_objc_msgSend");
extern Renderer send_number(Object, SEL) __asm__("_objc_msgSend");
extern void send_void(Object, SEL) __asm__("_objc_msgSend");
extern unsigned char _dispatch_main_q;
extern void dispatch_async_f(void *, void *, void (*)(void *));
extern unsigned long long dispatch_time(unsigned long long, long long);
extern void dispatch_after_f(unsigned long long, void *, void *, void (*)(void *));

enum { kSampleBuffer = 0, kOffscreen = 3 };
static Switch switch_renderer;
static SEL switch_selector;

static Method own_method(Class cls, SEL selector, const char *expected) {
  if (!cls) return 0;
  Method m = class_getInstanceMethod(cls, selector);
  Class parent = class_getSuperclass(cls);
  if (!m || (parent && m == class_getInstanceMethod(parent, selector))) return 0;
  const char *signature = method_getTypeEncoding(m);
  return signature && !strcmp(signature, expected) ? m : 0;
}

static _Bool prefer_sample_buffer(Object controller, SEL selector) {
  (void)controller;
  (void)selector;
  return 1;
}

// The system video decoder can return effectively empty NV12 pictures on
// some H.264 streams. The player's own decoder rendered the same streams in
// colour in an on/off/on test. Keep the sample-buffer display path in use.
static _Bool enable_hw_codec(Object config, SEL selector) {
  (void)config;
  (void)selector;
  return 0;
}

// The view owns just the current marker, never the request that retains the view.
// A later switch replaces the marker, even when the renderer kind is unchanged.
static char restore_key;
struct Restore {
  Object view, marker;
  unsigned retries;
};

static _Bool current_request(const struct Restore *request) {
  return objc_getAssociatedObject(request->view, &restore_key) == request->marker;
}

// The player requests the current renderer again on both PiP transitions.
// On return the original layer still reports "rendering" but its pictures
// stay in the PiP host. Let the transition settle, then ask the player to
// recreate its own layer. Avoid changing background or detached players.
static void restore_display(void *context) {
  struct Restore *request = context;
  Object view = request->view;
  if (current_request(request)) {
    Object app = send_object((Object)objc_getClass("UIApplication"), sel_registerName("sharedApplication"));
    if (app && (send_number(app, sel_registerName("applicationState")) != 0 ||
                !send_object(view, sel_registerName("window")))) {
      // A short foreground or window transition can straddle the first check.
      if (request->retries) {
        --request->retries;
        dispatch_after_f(dispatch_time(0, 250000000LL), &_dispatch_main_q, request, restore_display);
        return;
      }
    } else if (app && send_number(view, sel_registerName("getCurrentRenderer")) == kSampleBuffer &&
               current_request(request)) {
      switch_renderer(view, switch_selector, kOffscreen);
      // The player can synchronously request another renderer during the switch.
      if (current_request(request)) switch_renderer(view, switch_selector, kSampleBuffer);
    }
  }
  send_void(request->marker, sel_registerName("release"));
  send_void(view, sel_registerName("release"));
  free(request);
}

static _Bool select_renderer(Object view, SEL sel, Renderer kind) {
  struct Restore *request = kind == kSampleBuffer ? malloc(sizeof *request) : 0;
  Object marker = request ? send_object((Object)objc_getClass("NSObject"), sel_registerName("new")) : 0;
  objc_setAssociatedObject(view, &restore_key, marker, kRetainAtomic);
  if (!marker) {
    free(request);
    return switch_renderer(view, sel, kind);
  }
  *request = (struct Restore){send_object(view, sel_registerName("retain")), marker, 4};
  _Bool changed = switch_renderer(view, sel, kind);
  dispatch_after_f(dispatch_time(0, 950000000LL), &_dispatch_main_q, request, restore_display);
  return changed;
}

static void configure_player(void *ctx) {
  (void)ctx;
  const char *program = getprogname();
  if (!program || strcmp(program, "bili-universal")) return;
  const char *mode = getenv("IDROID_BILI_VIDEO");
  if (!mode) return;
  _Bool software = !strcmp(mode, "sample-software");
  if (!software && strcmp(mode, "sample")) return;
  Class player = objc_getClass("BFCPlayerControllerV2");
  Class view = objc_getClass("IJKVideoRenderer");
  if (!player || !view || !objc_getClass("IJKSampleBufferWrapView") ||
      !objc_getClass("IJKBGROffscreenWrapView")) return;
  // The name refers to the player's existing compatibility policy. No
  // device identity or system-wide Metal capabilities are changed.
  Method choice = own_method(player, sel_registerName("forceUseSampleBufferForM1Mac"), "B16@0:8");
  switch_selector = sel_registerName("switchRenderer:");
  Method change = own_method(view, switch_selector, "B24@0:8Q16");
  if (!choice || !change || !own_method(view, sel_registerName("getCurrentRenderer"), "Q16@0:8"))
    return;
  switch_renderer = (Switch)method_setImplementation(change, (IMP)select_renderer);
  method_setImplementation(choice, (IMP)prefer_sample_buffer);

  // Keep the player's decoder policy unless the green-frame comparison
  // was requested explicitly. Older players may lack this getter.
  if (!software) return;
  Method hw = own_method(objc_getClass("IJKMediaConfigParams"), sel_registerName("enableHwCodec"), "B16@0:8");
  if (hw) method_setImplementation(hw, (IMP)enable_hw_codec);
}

// Synchronous configuration during image loading exhausted the main stack
// in CoreFoundation and malloc on build 686. Let the main queue run first.
__attribute__((constructor)) static void prepare_player(void) {
  dispatch_async_f(&_dispatch_main_q, 0, configure_player);
}
