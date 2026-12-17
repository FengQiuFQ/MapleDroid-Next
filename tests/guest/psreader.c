// SPDX-License-Identifier: GPL-3.0-or-later
// Opt-in on a foreground Next phone. No bootstrapping or network traffic.
#include "../../guest/cellular/packet_service.h"
#include <stdio.h>

int main(void) {
  switch (packet_observation()) {
    case PS_REGISTERED: puts("ps observed=registered"); return 0;
    case PS_NOT_REGISTERED: puts("ps observed=not_registered"); return 1;
    case PS_UNKNOWN: puts("ps observed=unknown"); return 2;
    default: puts("ps source=unavailable"); return 3;
  }
}
