#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

# Runs the guest tests that check themselves (each prints "done" when everything held) on
# the device, one ikernel per test, and the host-side tests. Needs scripts/build.sh and
# scripts/build-guest.sh to have run. Stops a system booted with scripts/boot.sh; with
# IDROID_TARGET=app the tests run on the app's firmware beside the app's system, which goes
# on (scripts/run.sh); with IDROID_TARGET=local they run on this machine (arm64 Linux), no
# device and no adb.
#   scripts/test-guest.sh [--no-host] [test...]
cd "$(dirname "$0")/.." || exit 1
HOST=1
if [ "${1:-}" = --no-host ]; then HOST=0; shift; fi
TESTS="${*:-foundation installtxn spawn fork appfork xpcreply xpcburst ctstatus ctnative ctpublish ctreject ctwatch manyports portsets surfacetiles bigdir volattr pwritev setattrlist clone mementry mainpanel panelpower workloops workloop_sync bootfixes vmreclaim fileport killed exitquiet mincore persona auditsession settid isa portchurn devid workgroup remapshare vmcopy sendonce machnotify rwlock condtarget decoderthreads semshare surfaceport network kqclear hidmotion motionattitude timebase itimer aio threadinfo torch quickactions csreplace once location}"
# Android SELinux can deny the shell user pathname Unix sockets. The app and
# local targets run this by default. A shell with permission can request it explicitly.
if [ -z "$*" ] && [ "${IDROID_TARGET:-shell}" != shell ]; then TESTS="$TESTS loopdgram"; fi
if [ -z "$*" ]; then TESTS="$TESTS micaccess"; fi
if [ -z "$*" ]; then TESTS="$TESTS taskdyld"; fi
if [ "${IDROID_PREPARE:-}" != skip ]; then
  IDROID_PREPARE=only scripts/run.sh || exit 1
fi
# Keep the same "done" verdict. Network also prints addresses and gateways:
# report only fixed subtest names, once each, and only on a failing run.
passed() {
  if [ "$1" = ctnative ] || [ "$1" = ctpublish ] || [ "$1" = ctreject ] || [ "$1" = ctwatch ]; then
    # This test emits only selected selector names and anonymous counters.
    # Keep the first failing native boundary visible, not framework payloads.
    LC_ALL=C awk '/^ctnative |^ctpublish |^ctreject |^ctwatch / { print } /^done$/ { ok = 1 } END { exit !ok }'
    return
  fi
  if [ "$1" != network ]; then grep -q '^done$'; return; fi
  LC_ALL=C awk '
    /^done$/ { ok = 1; exit }
    /^network failed: (udp4|udp6|sockopts|listener|listener-replay|dup|dup-edge|evfilt-sock|interfaces|route|route-transfer|pair-stream|pair-dgram|refused|http)$/ {
      if (!seen[$3]++) failures = failures " " $3
    }
    END {
      if (!ok && failures != "") print "network failed:" failures
      exit !ok
    }'
}

# Preserve both the native program's exit status and its self-check verdict.
# A late crash or timeout after "done" is still a failure.
run_native() {
  native_test=$1
  shift
  native_out=$(IDROID_PREPARE=skip scripts/run.sh "/usr/local/bin/$native_test" "$@" 2>&1)
  native_status=$?
  if [ "$native_status" = 77 ] && [ "$native_test" = ctnative ] && [ "${1:-}" = radio ] &&
      printf '%s\n' "$native_out" | grep -Fxq 'ctnative skip=legacy_radio_selector_absent'; then
    printf '%s\n' "$native_out" | LC_ALL=C awk '/^ctnative / { print }'
    return 77
  fi
  printf '%s\n' "$native_out" | passed "$native_test"
  native_done=$?
  [ "$native_status" = 0 ] && [ "$native_done" = 0 ]
}

failed=0
for t in $TESTS; do
  if [ "$t" = ctreject ]; then
    for mode in subscription stewie unsupported; do
      if run_native "$t" "$mode"; then
        echo "ok      $t/$mode"
      else
        echo "FAILED  $t/$mode"; failed=1
      fi
    done
    continue
  fi
  if [ "$t" = ctnative ]; then
    # Native clients can share a process-wide connection. Isolate their error
    # paths so the missing-descriptor control cannot poison a later request.
    for mode in info data radio; do
      run_native "$t" "$mode"
      native_status=$?
      case "$native_status" in
        0) echo "ok      $t/$mode" ;;
        77) echo "SKIP    $t/$mode (legacy selector absent)" ;;
        *) echo "FAILED  $t/$mode"; failed=1 ;;
      esac
    done
    continue
  fi
  if [ "$t" = ctpublish ] || [ "$t" = ctwatch ]; then
    if run_native "$t"; then
      echo "ok      $t"
    else
      echo "FAILED  $t"
      failed=1
    fi
    continue
  fi
  if IDROID_PREPARE=skip scripts/run.sh /usr/local/bin/$t 2>&1 | passed "$t"; then
    echo "ok      $t"
    if [ "$t" = mainpanel ]; then
      for hz in 30 90 120; do
        if IDROID_PREPARE=skip scripts/run.sh --refresh "$hz" /usr/local/bin/mainpanel "$hz" 2>&1 | passed "$t"; then
          echo "ok      mainpanel ($hz Hz)"
        else
          echo "FAILED  mainpanel ($hz Hz)"
          failed=1
        fi
      done
    fi
  else
    echo "FAILED  $t"
    failed=1
  fi
done
if [ -z "$*" ] && [ "$HOST" = 1 ]; then
  if host_out=$(scripts/test-host.sh 2>&1) && printf '%s\n' "$host_out" | tail -n 1 | grep -q '^done$'; then
    echo "ok      locktest (host)"
  else
    echo "FAILED  locktest (host)"
    failed=1
  fi
fi
exit $failed
