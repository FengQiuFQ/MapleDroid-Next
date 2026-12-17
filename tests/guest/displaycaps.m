// SPDX-License-Identifier: GPL-3.0-or-later
// Read-only capability report after the guest window server is ready. No app is patched.
#import <UIKit/UIKit.h>
#import <QuartzCore/QuartzCore.h>
#include <dlfcn.h>
#include <sys/sysctl.h>
#include <mach/mach_time.h>
#include <stdio.h>

static void opt_in(NSDictionary* info, const char* scope) {
  id value = info[@"CADisableMinimumFrameDurationOnPhone"];
  printf("%s.CADisableMinimumFrameDurationOnPhone=%s\n", scope,
         info ? (value ? ([value boolValue] ? "true" : "false") : "absent") : "unknown-plist");
}

static void report(id object, NSString* label, NSString* key) {
  if (!object || ![object respondsToSelector:NSSelectorFromString(key)]) {
    printf("%s.%s=unavailable\n", label.UTF8String, key.UTF8String);
    return;
  }
  @try {
    id value = [object valueForKey:key];
    printf("%s.%s=%s\n", label.UTF8String, key.UTF8String, value ? [[value description] UTF8String] : "absent");
  } @catch (NSException* exception) {
    printf("%s.%s=query-failed\n", label.UTF8String, key.UTF8String);
  }
}

int main(int argc, char** argv) {
  @autoreleasepool {
    char machine[64] = {};
    size_t size = sizeof machine;
    if (sysctlbyname("hw.machine", machine, &size, NULL, 0)) return 1;
    printf("hw.machine=%s\n", machine);
    mach_timebase_info_data_t tb;
    if (mach_timebase_info(&tb)) return 2;
    printf("mach.timebase=%u/%u\n", tb.numer, tb.denom);

    // This application setting and the screen's capability are independent. Only read
    // the explicitly named game's plist, never replace it or opt that game in for it.
    opt_in(NSBundle.mainBundle.infoDictionary, "probe");
    if (argc == 2)
      opt_in([NSDictionary dictionaryWithContentsOfFile:[NSString stringWithUTF8String:argv[1]]], "inspected-app");

    UIScreen* screen = UIScreen.mainScreen;
    printf("probe.UIScreen.maximumFramesPerSecond=%ld\n", (long)screen.maximumFramesPerSecond);
    id display = nil;
    Class cls = NSClassFromString(@"CADisplay");
    @try { display = [cls valueForKey:@"mainDisplay"]; }
    @catch (NSException* exception) {}
    for (NSString* key in @[@"maximumFramesPerSecond", @"minimumFrameDuration", @"heartbeatRate"])
      report(display, @"CADisplay", key);
    id mode = nil;
    @try { mode = [display valueForKey:@"currentMode"]; }
    @catch (NSException* exception) {}
    report(mode, @"CADisplayMode", @"refreshRate");

    // These are diagnostic question names, not evidence a given firmware implements
    // them. Preserve absent separately from false; never populate MobileGestalt answers.
    void* gestalt = dlopen("/usr/lib/libMobileGestalt.dylib", RTLD_LAZY);
    CFTypeRef (*answer)(CFStringRef) = gestalt ? dlsym(gestalt, "MGCopyAnswer") : NULL;
    for (NSString* key in @[@"DeviceSupportsProMotion", @"DeviceSupports120HzRefreshRate",
                            @"main-screen-refresh-rate"]) {
      CFTypeRef value = answer ? answer((__bridge CFStringRef)key) : NULL;
      NSString* text = value ? [(__bridge id)value description] : @"unknown-key-or-unavailable";
      printf("MobileGestalt.%s=%s\n", key.UTF8String, text.UTF8String);
      if (value) CFRelease(value);
    }
    if (gestalt) dlclose(gestalt);
    puts("Capability report only: no display-link cadence or game frames were measured.");
  }
  return 0;
}
