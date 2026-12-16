// SPDX-License-Identifier: GPL-3.0-or-later
// Names: 24B156 inventory (Next docs/maple-next/README.md and v08).
// Signature: Apple launchd/liblaunch/bootstrap.h, bootstrap_look_up.
// Its presence in the iOS runtime is not assumed. No private SDK header.
#include "ctprobe.h"
#include <dlfcn.h>
#if __has_include(<servers/bootstrap.h>)
#include <servers/bootstrap.h>
#endif

// A lookup failure is not evidence of global absence. Never guess SDK codes.
static const char *no_right_reason(kern_return_t kr) {
  if (!kr) return "invalid_port";
#ifdef BOOTSTRAP_UNKNOWN_SERVICE
  if (kr == BOOTSTRAP_UNKNOWN_SERVICE) return "unknown_in_namespace";
#endif
#ifdef BOOTSTRAP_NOT_PRIVILEGED
  if (kr == BOOTSTRAP_NOT_PRIVILEGED) return "not_privileged";
#endif
  return "lookup_error";
}

int main(int argc, char **argv) {
  if (argc != 2) return 64;
  const char *name;
  if (!strcmp(argv[1], "lookup-ct")) name = "com.apple.commcenter.coretelephony.xpc";
  else if (!strcmp(argv[1], "lookup-cc")) name = "com.apple.commcenter.xpc";
  else return 64;

  if (ct_begin()) return 70;
  // A standalone ikernel has no system bootstrap even when it shares the
  // phone's files. Establish scope before attributing failure to liblaunch.
  mach_port_t bp = MACH_PORT_NULL, service = MACH_PORT_NULL;
  if (ct_bootstrap(&bp)) return 10;
  typedef kern_return_t (*Lookup)(mach_port_t, const char *, mach_port_t *);
  Lookup lookup = (Lookup)dlsym(RTLD_DEFAULT, "bootstrap_look_up");
  if (!lookup) {
    mach_port_deallocate(mach_task_self(), bp);
    puts("ct lookup=symbol_unavailable");
    return 12;
  }
  printf("ct lookup=%s framework=not_called\n", name);
  kern_return_t kr = lookup(bp, name, &service);
  printf("ct lookup_return_kr=%d ipc_reply=unproven\n", kr);
  mach_port_deallocate(mach_task_self(), bp);
  if (kr || !MACH_PORT_VALID(service)) {
    printf("ct lookup=no_right kr=%d ipc_reply=unproven reason=%s\n", kr, no_right_reason(kr));
    return 11;
  }
  mach_port_type_t type = 0;
  kr = mach_port_type(mach_task_self(), service, &type);
  mach_port_deallocate(mach_task_self(), service);
  int send = !kr && (type & MACH_PORT_TYPE_SEND);
  printf("ct lookup=%s type_kr=%d ipc_reply=unproven\n", send ? "send_right" : "unconfirmed", kr);
  return send ? 0 : 13;
}
