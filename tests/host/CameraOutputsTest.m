// SPDX-License-Identifier: GPL-3.0-or-later
// On macOS: clang tests/host/CameraOutputsTest.m -framework Foundation -framework CoreMedia
//   -framework CoreVideo -framework Accelerate -o /tmp/camera-outputs && /tmp/camera-outputs
#import "../../guest/camera/provider.m"
#include <assert.h>

// Stand in for the private object factory. The pump and pixel pools are real.
static struct StreamState state;
void *CMBaseObjectGetDerivedStorage(CFTypeRef stream) { return &state; }
const void *FigCaptureDeviceGetClassID(void) { abort(); }
const void *FigCaptureStreamGetClassID(void) { abort(); }
int CMDerivedObjectCreate(CFAllocatorRef a, const void *b, const void *c, CFTypeRef *d) { abort(); }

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
    pthread_mutex_init(&state.lock, NULL);
    pthread_cond_init(&state.done, NULL);
    state.lockInit = true;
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
    rewind(input);
    state.control = dup(fileno(input)) + 1;
    state.pumping = true;
    pump(CFRetain(stream), dup(fileno(input)), state.session, CFSTR("PortTypeFront"));
    fclose(input);
    assert(previews == 4 && frames == 2 && photos == 1);
    stream_dispose(stream);
  }
}

static void run_small_frames(CFTypeRef stream, bool zeroTimestamps) {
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
  rewind(input);
  state.control = dup(fileno(input)) + 1;
  state.pumping = true;
  pump(CFRetain(stream), dup(fileno(input)), state.session, CFSTR("PortTypeFront"));
  fclose(input);
  assert(!state.control && !state.pumping && !state.hasPumpThread);
}

static void init_stream(void) {
  assert(!state.lockInit && !state.properties);
  pthread_mutex_init(&state.lock, NULL);
  pthread_cond_init(&state.done, NULL);
  state.lockInit = true;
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
  rewind(input);
  state.control = control[0] + 1;
  state.pumping = true;
  pump(CFRetain(stream), dup(fileno(input)), state.session, CFSTR("PortTypeFront"));
  fclose(input);
  close(control[1]);
  assert(previews == 1 && photos == 1 && state.pendingStills == nil);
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

int main(void) {
  @autoreleasepool {
    test_dynamic_outputs();
    test_dynamic_outputs();  // Reopen after the old handler/pool snapshot is released.
    test_zero_timestamps();
    test_reconfigure(true);
    test_reconfigure(false);
    test_shutter_ownership();
    test_callback_stop();
    test_non_nv12_pool();
    puts("camera outputs: dynamic enable/disable, restart, reconfigure, stop, format: OK");
  }
}
