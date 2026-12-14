// SPDX-License-Identifier: GPL-3.0-or-later
// SDK-declared read-only CTTelephonyNetworkInfo properties. Only inspect
// presence/emptiness, never service keys, carrier, SIM or technology values.
#import <Foundation/Foundation.h>
#import <CoreTelephony/CTTelephonyNetworkInfo.h>
#include "ctprobe.h"

int main(int argc, char **argv) {
  if (argc != 2) return 64;
  int init_only = !strcmp(argv[1], "init-only");
  int legacy = !strcmp(argv[1], "legacy");
  if (!init_only && !legacy && strcmp(argv[1], "getter")) return 64;
  if (ct_begin()) return 70;
  mach_port_t bp = MACH_PORT_NULL;
  int no_bootstrap = ct_bootstrap(&bp);
  if (no_bootstrap) puts("ct scope=local_only");
  else mach_port_deallocate(mach_task_self(), bp);

  @autoreleasepool {
    @try {
      puts("ct framework=init");
      CTTelephonyNetworkInfo *info = [[CTTelephonyNetworkInfo alloc] init];
      if (!info) {
        puts("ct framework=init_failed");
        return 22;
      }
      if (init_only) {
        puts("ct framework=initialized getter=not_called ipc_reply=unproven");
        return no_bootstrap ? 10 : 0;
      }
      int missing, empty;
      if (!legacy) {
        puts("ct call=serviceCurrentRadioAccessTechnology");
        NSDictionary *snapshot = info.serviceCurrentRadioAccessTechnology;
        puts("ct getter=returned ipc_reply=unproven");
        missing = snapshot == nil;
        empty = snapshot.count == 0;
      } else {
        // Explicit v08 comparison only; no second call on a nil result.
        puts("ct call=currentRadioAccessTechnology");
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        NSString *snapshot = info.currentRadioAccessTechnology;
#pragma clang diagnostic pop
        puts("ct getter=returned ipc_reply=unproven");
        missing = snapshot == nil;
        empty = snapshot.length == 0;
      }
      printf("ct framework_return=%s ipc_reply=unproven\n", missing ? "nil" : empty ? "empty" : "nonempty");
      return no_bootstrap ? 10 : missing ? 24 : empty ? 26 : 0;
    } @catch (id exception) {
      (void)exception;
      puts("ct framework=exception ipc_reply=unproven");
      return 25;
    }
  }
}
