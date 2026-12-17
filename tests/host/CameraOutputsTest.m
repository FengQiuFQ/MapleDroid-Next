// SPDX-License-Identifier: GPL-3.0-or-later
// On macOS: clang tests/host/CameraOutputsTest.m -framework Foundation -framework CoreMedia
//   -framework CoreVideo -framework Accelerate -o /tmp/camera-outputs && /tmp/camera-outputs
#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <unistd.h>
#include <assert.h>

// Exercise the real start_stream, but pause its queue between publishing the
// session and entering the pump so either half of a Fig update can intervene.
static int inputFD = -1;
static dispatch_block_t queuedPump;
static int fixture_open(const char *path, int flags, ...);
static void fixture_dispatch(dispatch_queue_t queue, dispatch_block_t block);
#define open fixture_open
#define dispatch_async fixture_dispatch
#import "../../guest/camera/provider.m"
#undef open
#undef dispatch_async

// Stand in for the private object factory. The pump and pixel pools are real.
static struct StreamState state;
void *CMBaseObjectGetDerivedStorage(CFTypeRef stream) { return &state; }
const void *FigCaptureDeviceGetClassID(void) { abort(); }
const void *FigCaptureStreamGetClassID(void) { abort(); }
int CMDerivedObjectCreate(CFAllocatorRef a, const void *b, const void *c, CFTypeRef *d) { abort(); }

static int fixture_open(const char *path, int flags, ...) {
  if (!strcmp(path, "/camera-test")) {
    assert(inputFD >= 0);
    return dup(inputFD);
  }
  return open(path, flags);
}

static void fixture_dispatch(dispatch_queue_t queue, dispatch_block_t block) {
  assert(!queuedPump);
  queuedPump = [block copy];
}

static void init_stream(void) {
  assert(!state.lockInit && !state.properties && !queuedPump);
  pthread_mutex_init(&state.lock, NULL);
  pthread_cond_init(&state.done, NULL);
  state.lockInit = true;
  state.device = "/camera-test";
  state.port = CFRetain(CFSTR("PortTypeFront"));
}

static void start_input(CFTypeRef stream, FILE *input) {
  rewind(input);
  inputFD = fileno(input);
  assert(!start_stream(stream));
  inputFD = -1;
  assert(state.pumping && state.control && queuedPump);
}

static void finish_input(FILE *input) {
  dispatch_block_t block = queuedPump;
  queuedPump = nil;
  block();
  [block release];
  fclose(input);
  assert(!state.control && !state.pumping && !state.hasPumpThread);
}

static NSDictionary *configuration(int width, int height) {
  NSDictionary *attrs = @{(id)kCVPixelBufferWidthKey: @(width),
                          (id)kCVPixelBufferHeightKey: @(height),
                          (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)};
  CVPixelBufferPoolRef pool = NULL;
  assert(!CVPixelBufferPoolCreate(NULL, NULL, (CFDictionaryRef)attrs, &pool));
  NSDictionary *config = @{@"BufferPool": (id)pool};
  CVPixelBufferPoolRelease(pool);
  return config;
}

static void test_dynamic_outputs(void) {
  @autoreleasepool {
    CFTypeRef stream = CFSTR("test");
    init_stream();
    __block int previews = 0, frames = 0, photos = 0;
    __block CMTime previewTime = kCMTimeInvalid;
    NSDictionary *previewOnly = @{@"PrimaryScaler": @YES, @"StillImage": @YES, @"Extra": @NO};
    NSDictionary *both = @{@"PrimaryScaler": @YES, @"StillImage": @YES, @"Extra": @YES};
    FrameHandler preview = ^(CVPixelBufferRef image, CMTime pts) {
      assert(CVPixelBufferGetWidth(image) == 1440);
      previewTime = pts;
      if (++previews == 1)
        set(stream, CFSTR("VideoOutputsEnabled"), (CFTypeRef)both);
    };
    FrameHandler data = ^(CVPixelBufferRef image, CMTime pts) {
      assert(CVPixelBufferGetWidth(image) == 640 && CVPixelBufferGetHeight(image) == 480);
      assert(CMTIME_IS_VALID(pts) && CMTimeCompare(pts, previewTime) == 0);
      assert(!CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly));
      assert(*(uint8_t *)CVPixelBufferGetBaseAddressOfPlane(image, 0) == 42);
      CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
      if (++frames == 2)
        set(stream, CFSTR("VideoOutputsEnabled"), (CFTypeRef)previewOnly);
    };
    FrameHandler photo = ^(CVPixelBufferRef image, CMTime pts) { photos++; };
    NSDictionary *handlers = @{@"PrimaryScaler": @{@"PixelBufferHandler": [[preview copy] autorelease]},
                               @"Extra": @{@"PixelBufferHandler": [[data copy] autorelease]},
                               @"StillImage": @{@"PixelBufferHandler": [[photo copy] autorelease]}};
    NSDictionary *configs = @{@"PrimaryScaler": configuration(1440, 1080),
                              @"Extra": configuration(640, 480), @"StillImage": configuration(16, 16)};
    set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)handlers);
    set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)configs);
    set(stream, CFSTR("VideoOutputsEnabled"), (CFTypeRef)previewOnly);

    FILE *input = tmpfile();
    assert(input);
    struct FrameSize sizes[] = {{1440, 1080}, {16, 16}};
    assert(fwrite(sizes, sizeof sizes, 1, input) == 1);
    uint8_t *pixels = malloc(1440 * 1080 * 3 / 2);
    memset(pixels, 42, 1440 * 1080 * 3 / 2);
    for (int i = 0; i < 5; ++i) {
      uint8_t tag = i == 2;
      int64_t ts = 1000000000LL + i * 33333333LL;
      assert(fwrite(&tag, 1, 1, input) == 1);
      assert(fwrite(&ts, sizeof ts, 1, input) == 1);
      assert(fwrite(pixels, sizes[tag].width * sizes[tag].height * 3 / 2, 1, input) == 1);
    }
    free(pixels);
    start_input(stream, input);
    finish_input(input);
    assert(previews == 4 && frames == 2 && photos == 1);
    stream_dispose(stream);
  }
}

static FILE *small_frames(bool zeroTimestamps) {
  FILE *input = tmpfile();
  assert(input);
  struct FrameSize sizes[] = {{16, 16}, {16, 16}};
  assert(fwrite(sizes, sizeof sizes, 1, input) == 1);
  uint8_t pixels[16 * 16 * 3 / 2];
  memset(pixels, 42, sizeof pixels);
  for (int i = 0; i < 3; ++i) {
    uint8_t tag = 0;
    int64_t ts = zeroTimestamps ? (i < 2 ? 0 : 1000000000000LL)
                                : 1000000000LL + i * 33333333LL;
    assert(fwrite(&tag, 1, 1, input) == 1);
    assert(fwrite(&ts, sizeof ts, 1, input) == 1);
    assert(fwrite(pixels, sizeof pixels, 1, input) == 1);
  }
  return input;
}

static void run_small_frames(CFTypeRef stream, bool zeroTimestamps) {
  FILE *input = small_frames(zeroTimestamps);
  start_input(stream, input);
  finish_input(input);
}

static void test_zero_timestamps(void) {
  init_stream();
  CFTypeRef stream = CFSTR("zero-timestamps");
  __block CMTime frameTime = kCMTimeInvalid;
  __block int previews = 0, extra = 0;
  CMTime before = CMClockGetTime(CMClockGetHostTimeClock());
  FrameHandler preview = ^(CVPixelBufferRef pixel, CMTime pts) {
    assert(CMTIME_IS_VALID(pts));
    frameTime = pts;
    previews++;
  };
  FrameHandler data = ^(CVPixelBufferRef pixel, CMTime pts) {
    assert(CMTimeCompare(pts, frameTime) == 0);
    extra++;
  };
  set(stream, CFSTR("VideoOutputsEnabled"), (CFTypeRef)@{@"PrimaryScaler": @YES, @"Extra": @YES});
  set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)@{
      @"PrimaryScaler": @{@"PixelBufferHandler": [[preview copy] autorelease]},
      @"Extra": @{@"PixelBufferHandler": [[data copy] autorelease]}});
  set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)@{
      @"PrimaryScaler": configuration(16, 16), @"Extra": configuration(16, 16)});
  run_small_frames(stream, true);
  CMTime after = CMClockGetTime(CMClockGetHostTimeClock());
  assert(previews == 3 && extra == 3);
  // The first nonzero camera timestamp reanchors; it is not an absolute offset from zero.
  assert(CMTimeCompare(frameTime, before) >= 0 && CMTimeCompare(frameTime, after) <= 0);
  stream_dispose(stream);
}

static void test_reconfigure(bool handlerFirst) {
  init_stream();
  CFTypeRef stream = CFSTR("reconfigure");
  __block int before = 0, after = 0;
  FrameHandler replacement = ^(CVPixelBufferRef pixel, CMTime pts) {
    assert(CVPixelBufferGetWidth(pixel) == 8 && CVPixelBufferGetHeight(pixel) == 8);
    assert(CMTIME_IS_VALID(pts));
    after++;
  };
  NSDictionary *newHandlers = @{@"Extra": @{@"PixelBufferHandler": [[replacement copy] autorelease]}};
  NSDictionary *newConfigs = @{@"Extra": configuration(8, 8)};
  FrameHandler original = ^(CVPixelBufferRef pixel, CMTime pts) {
    assert(CVPixelBufferGetWidth(pixel) == 16);
    before++;
    // Process a whole frame between the two property writes, in either order.
    if ((before == 1) == handlerFirst)
      set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)newHandlers);
    else
      set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)newConfigs);
  };
  set(stream, CFSTR("VideoOutputsEnabled"), (CFTypeRef)@{@"Extra": @YES});
  set(stream, CFSTR("VideoOutputHandlers"),
      (CFTypeRef)@{@"Extra": @{@"PixelBufferHandler": [[original copy] autorelease]}});
  set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)@{@"Extra": configuration(16, 16)});
  run_small_frames(stream, false);
  assert(before == 2 && after == 1);
  stream_dispose(stream);
}

static void test_startup_pair(bool handlerFirst) {
  init_stream();
  CFTypeRef stream = CFSTR("startup-pair");
  __block int before = 0, after = 0;
  FrameHandler replacement = ^(CVPixelBufferRef pixel, CMTime pts) {
    assert(CVPixelBufferGetWidth(pixel) == 8 && CVPixelBufferGetHeight(pixel) == 8);
    after++;
  };
  NSDictionary *handlers = @{@"Extra": @{@"PixelBufferHandler": [[replacement copy] autorelease]}};
  NSDictionary *configs = @{@"Extra": configuration(8, 8)};
  FrameHandler original = ^(CVPixelBufferRef pixel, CMTime pts) {
    assert(CVPixelBufferGetWidth(pixel) == 16);
    before++;
    if (handlerFirst)
      set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)configs);
    else
      set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)handlers);
  };
  set(stream, CFSTR("VideoOutputsEnabled"), (CFTypeRef)@{@"Extra": @YES});
  set(stream, CFSTR("VideoOutputHandlers"),
      (CFTypeRef)@{@"Extra": @{@"PixelBufferHandler": [[original copy] autorelease]}});
  set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)@{@"Extra": configuration(16, 16)});
  FILE *input = small_frames(false);
  start_input(stream, input);
  // This update is after pumping=true but before the first pump instruction.
  if (handlerFirst)
    set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)handlers);
  else
    set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)configs);
  finish_input(input);
  assert(before == 1 && after == 2);
  stream_dispose(stream);
}

static void test_shutter_ownership(void) {
  init_stream();
  CFTypeRef stream = CFSTR("pending-shutter");
  int control[2];
  assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, control));
  const int command_fd = control[1];
  __block int previews = 0, photos = 0;
  FrameHandler replacement = ^(CVPixelBufferRef image, CMTime pts) {
    assert(!"an accepted shutter must not change recipient");
  };
  FrameHandler photo = ^(CVPixelBufferRef image, CMTime pts) {
    assert(CVPixelBufferGetWidth(image) == 16);
    photos++;
  };
  FrameHandler preview = ^(CVPixelBufferRef image, CMTime pts) {
    if (++previews != 1) return;
    assert(!set(stream, CFSTR("StillImageCaptureNow"), kCFBooleanTrue));
    uint8_t command = 0;
    assert(read(command_fd, &command, 1) == 1 && command == 1);
    // Disable before another pump refresh: no new shutter is accepted from cached eligibility.
    set(stream, CFSTR("VideoOutputsEnabled"), (CFTypeRef)@{@"PrimaryScaler": @YES});
    assert(set(stream, CFSTR("StillImageCaptureNow"), kCFBooleanTrue) == -12780);
    set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)@{
        @"StillImage": @{@"PixelBufferHandler": [[replacement copy] autorelease]}});
    set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)@{
        @"StillImage": configuration(8, 8)});
  };
  set(stream, CFSTR("VideoOutputsEnabled"), (CFTypeRef)@{@"PrimaryScaler": @YES, @"StillImage": @YES});
  set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)@{
      @"PrimaryScaler": @{@"PixelBufferHandler": [[preview copy] autorelease]},
      @"StillImage": @{@"PixelBufferHandler": [[photo copy] autorelease]}});
  set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)@{
      @"PrimaryScaler": configuration(16, 16), @"StillImage": configuration(16, 16)});
  FILE *input = tmpfile();
  assert(input);
  struct FrameSize sizes[] = {{16, 16}, {16, 16}};
  assert(fwrite(sizes, sizeof sizes, 1, input) == 1);
  uint8_t pixels[16 * 16 * 3 / 2];
  memset(pixels, 42, sizeof pixels);
  for (uint8_t tag = 0; tag < 2; ++tag) {
    int64_t ts = 1000000000LL + tag * 33333333LL;
    assert(fwrite(&tag, 1, 1, input) == 1);
    assert(fwrite(&ts, sizeof ts, 1, input) == 1);
    assert(fwrite(pixels, sizeof pixels, 1, input) == 1);
  }
  start_input(stream, input);
  close(state.control - 1);
  state.control = control[0] + 1;
  finish_input(input);
  close(control[1]);
  assert(previews == 1 && photos == 1);
  stream_dispose(stream);
}

static FILE *still_frame(void) {
  FILE *input = tmpfile();
  assert(input);
  struct FrameSize sizes[] = {{16, 16}, {16, 16}};
  assert(fwrite(sizes, sizeof sizes, 1, input) == 1);
  uint8_t pixels[16 * 16 * 3 / 2];
  memset(pixels, 42, sizeof pixels);
  const uint8_t tag = 1;
  const int64_t ts = 1000000000LL;
  assert(fwrite(&tag, 1, 1, input) == 1);
  assert(fwrite(&ts, sizeof ts, 1, input) == 1);
  assert(fwrite(pixels, sizeof pixels, 1, input) == 1);
  return input;
}

static void test_missing_shutter_response(bool handlerFirst) {
  init_stream();
  CFTypeRef stream = CFSTR("missing-shutter-response");
  int control[2];
  assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, control));
  __block int oldPhotos = 0, newPhotos = 0;
  FrameHandler replacement = ^(CVPixelBufferRef image, CMTime pts) {
    assert(CVPixelBufferGetWidth(image) == 8 && CVPixelBufferGetHeight(image) == 8);
    newPhotos++;
  };
  FrameHandler photo = ^(CVPixelBufferRef image, CMTime pts) {
    assert(CVPixelBufferGetWidth(image) == 16 && CVPixelBufferGetHeight(image) == 16);
    oldPhotos++;
  };
  NSDictionary *oldHandlers = @{@"StillImage": @{@"PixelBufferHandler": [[photo copy] autorelease]}};
  NSDictionary *oldConfigs = @{@"StillImage": configuration(16, 16)};
  NSDictionary *newHandlers = @{@"StillImage": @{@"PixelBufferHandler": [[replacement copy] autorelease]}};
  NSDictionary *newConfigs = @{@"StillImage": configuration(8, 8)};
  set(stream, CFSTR("VideoOutputsEnabled"), (CFTypeRef)@{@"StillImage": @YES});
  if (handlerFirst)
    set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)oldHandlers);
  else
    set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)oldConfigs);
  // A stream must not start with just one half of its initial StillImage pair.
  assert(start_stream(stream) == -12780);
  assert(!state.control && !state.pumping && !queuedPump);
  if (handlerFirst)
    set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)oldConfigs);
  else
    set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)oldHandlers);

  FILE *input = still_frame();
  start_input(stream, input);
  close(state.control - 1);
  state.control = control[0] + 1;
  assert(!set(stream, CFSTR("StillImageCaptureNow"), kCFBooleanTrue));
  uint8_t command = 0;
  assert(read(control[1], &command, 1) == 1 && command == 1);
  // Android can drop this first request while session==null without closing
  // the socket. A second A request still uses the complete startup pair while
  // one half of B is pending, before the first queued pump instruction.
  if (handlerFirst)
    set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)newHandlers);
  else
    set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)newConfigs);
  assert(!set(stream, CFSTR("StillImageCaptureNow"), kCFBooleanTrue));
  assert(read(control[1], &command, 1) == 1 && command == 1);
  if (handlerFirst)
    set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)newConfigs);
  else
    set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)newHandlers);
  assert(set(stream, CFSTR("StillImageCaptureNow"), kCFBooleanTrue) == -12780 &&
         "a changed still recipient requires restart");
  // A replacement of either identity alone must also reject a new shutter.
  set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)oldHandlers);
  set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)newConfigs);
  assert(set(stream, CFSTR("StillImageCaptureNow"), kCFBooleanTrue) == -12780 &&
         "a changed still pool requires restart");
  set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)newHandlers);
  set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)oldConfigs);
  assert(set(stream, CFSTR("StillImageCaptureNow"), kCFBooleanTrue) == -12780 &&
         "a changed still handler requires restart");
  set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)newHandlers);
  set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)newConfigs);
  ssize_t n;
  do {
    n = recv(control[1], &command, 1, MSG_DONTWAIT);
  } while (n < 0 && errno == EINTR);
  assert(n == -1 && (errno == EAGAIN || errno == EWOULDBLOCK) &&
         "a rejected shutter must not send a command");
  // Only the accepted second A request has a tagged response. Completing B
  // must not redirect this old frame or manufacture a response to the lost A.
  finish_input(input);
  close(control[1]);
  assert(oldPhotos == 1 && newPhotos == 0);
  assert(!stop_stream(stream));

  // Restart on the same stream activates the committed B handler and pool.
  assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, control));
  input = still_frame();
  start_input(stream, input);
  close(state.control - 1);
  state.control = control[0] + 1;
  assert(!set(stream, CFSTR("StillImageCaptureNow"), kCFBooleanTrue));
  assert(read(control[1], &command, 1) == 1 && command == 1);
  finish_input(input);
  close(control[1]);
  assert(oldPhotos == 1 && newPhotos == 1);
  stream_dispose(stream);
}

static void test_callback_stop(void) {
  init_stream();
  CFTypeRef stream = CFSTR("stop");
  __block int previews = 0, extra = 0;
  FrameHandler preview = ^(CVPixelBufferRef pixel, CMTime pts) {
    previews++;
    assert(!stop_stream(stream));
  };
  FrameHandler data = ^(CVPixelBufferRef pixel, CMTime pts) { extra++; };
  set(stream, CFSTR("VideoOutputsEnabled"), (CFTypeRef)@{@"PrimaryScaler": @YES, @"Extra": @YES});
  set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)@{
      @"PrimaryScaler": @{@"PixelBufferHandler": [[preview copy] autorelease]},
      @"Extra": @{@"PixelBufferHandler": [[data copy] autorelease]}});
  set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)@{
      @"PrimaryScaler": configuration(16, 16), @"Extra": configuration(16, 16)});
  run_small_frames(stream, false);
  assert(previews == 1 && extra == 0);
  stream_dispose(stream);
}

static void test_non_nv12_pool(void) {
  init_stream();
  CFTypeRef stream = CFSTR("format");
  __block int frames = 0;
  FrameHandler unexpected = ^(CVPixelBufferRef pixel, CMTime pts) { assert(!"non-NV12 callback"); };
  FrameHandler data = ^(CVPixelBufferRef pixel, CMTime pts) { frames++; };
  CVPixelBufferPoolRef pool = NULL;
  NSDictionary *attrs = @{(id)kCVPixelBufferWidthKey: @16, (id)kCVPixelBufferHeightKey: @16,
      (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange)};
  assert(!CVPixelBufferPoolCreate(NULL, NULL, (CFDictionaryRef)attrs, &pool));
  set(stream, CFSTR("VideoOutputsEnabled"), (CFTypeRef)@{@"PrimaryScaler": @YES, @"Extra": @YES});
  set(stream, CFSTR("VideoOutputHandlers"), (CFTypeRef)@{
      @"PrimaryScaler": @{@"PixelBufferHandler": [[unexpected copy] autorelease]},
      @"Extra": @{@"PixelBufferHandler": [[data copy] autorelease]}});
  set(stream, CFSTR("VideoOutputConfigurations"), (CFTypeRef)@{
      @"PrimaryScaler": @{@"BufferPool": (id)pool}, @"Extra": configuration(16, 16)});
  CVPixelBufferPoolRelease(pool);
  run_small_frames(stream, false);
  assert(frames == 3);
  stream_dispose(stream);
}

int main(int argc, char **argv) {
  @autoreleasepool {
    if (argc == 2 && !strcmp(argv[1], "--startup-pair")) {
      test_startup_pair(true);
      test_startup_pair(false);
      puts("camera startup pair: both publication orders: OK");
      return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--still-session")) {
      test_missing_shutter_response(true);
      test_missing_shutter_response(false);
      puts("camera still admission: partial pair, rejection, old frame, restart: OK");
      return 0;
    }
    test_dynamic_outputs();
    test_dynamic_outputs();  // Reopen after the old handler/pool snapshot is released.
    test_zero_timestamps();
    test_reconfigure(true);
    test_reconfigure(false);
    test_startup_pair(true);
    test_startup_pair(false);
    puts("camera startup pair: both publication orders: OK");
    test_shutter_ownership();
    test_missing_shutter_response(true);
    test_missing_shutter_response(false);
    puts("camera still admission: partial pair, rejection, old frame, restart: OK");
    test_callback_stop();
    test_non_nv12_pool();
    puts("camera outputs: dynamic enable/disable, restart, reconfigure, stop, format: OK");
  }
}
