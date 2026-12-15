// SPDX-License-Identifier: GPL-3.0-or-later
// One explicit invocation. Read three numeric statuses, not the wrapper's
// exit code. A standalone process may have no launchd bootstrap (10 -5 -5).
#include "../../guest/installer/cell_qa.h"

int main(void) {
  cellRun(STDOUT_FILENO);
  return 0;
}
