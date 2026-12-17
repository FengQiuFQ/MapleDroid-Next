# AGENTS.md

Guidance for coding agents working in the iDroid repository. Read this file first; load the
deeper references under `docs/` and `gpu/` only when your task touches those areas.

## Maple-iDroid-Next maintenance

`FengQiuFQ/MapleDroid-Next` maintains `Maple-iDroid-Next` as its performance integration
branch. Keep `main` a fast-forward mirror of `tiann/iDroid:main`. Fetch and record
the upstream SHA before integrating. If the mirror diverges, preserve both histories
and investigate. Merge upstream into Next, check for equivalent changes, and retire
redundant patches without rewriting published history. Keep experiments separate.
Keep Next performance work here. Send only separately approved portable fixes upstream.
Preserve original authors, sign-offs, licenses and source commits. Check the GPU
patch sequence after every sync. Keep local signing files and raw device data private.

Claim a specific hot path, branch and test on the [Next board](https://github.com/FengQiuFQ/MapleDroid-Next/issues/4#issuecomment-7703090995).
Work in a separate checkout. When the source establishes redundant work, remove
it without waiting for device access. Sign off the commit and open a focused
Next draft. Run builds and targeted regressions on GitHub Actions. Reuse checks
for the same revision and avoid repeating them locally. Keep local work to
source edits, analysis of existing data and device verification.

For a device candidate, dispatch APK on the candidate branch with `next_qa`
enabled. Match the run SHA and artifact checksum. This builds the isolated
`dev.maple.framelab` package with version code 350 and a temporary key.
Keep Daily signing files private. Preserve the installed package and data
until the package ID, version and signing certificate match the intended
upgrade. The normal APK and release paths retain their original identity.

Each owner takes their change through diagnosis, implementation, targeted
regression, a signed-off PR, review fixes, merge and verification on the remote
Next branch. Resolve overlaps with the other owner before merging. Check the
tested head and dependencies again after a base update. Record the result,
remaining device checks and a rollback point. If blocked, name the exact
dependency and advance independent work in the same area.

Batch compatible changes in one device candidate. The release owner coordinates
the package, data preservation and exclusive device access. Each contributor
prepares their checks, runs them in the assigned window or reuses a shared
capture, analyzes the result and fixes regressions. Share one gesture sequence
across performance teams. Keep risky rendering or synchronization changes
independently reversible. Record code integration and device acceptance separately.

Prioritize visible stalls during app launch, switching, notification animations and
rapid scroll reversals on SM8850 / Adreno 840. Investigate CPU waits, memory pressure,
process restarts and GPU work together. Preserve app data, location, networking,
the normal non-root path and the device's thermal limits. Verify App Store browsing,
download, installation, first launch and local IPA import separately. Use ASoftware
and OneiOS as references. Verify their behavior on comparable workloads before
claiming parity. Keep source and license provenance for any port.

Use the native iOS behavior as the reference. Locate the first divergence
between the guest request, host operation, completion and guest-visible result.
For rendering, remove extra work on the same frame, not effects, samples or
resolution. Preserve synchronization and test both uninterrupted and resumed
draws. Check pixels and input latency as well as throughput. Treat zero added
overhead as a design target, not a measured result.

For features, test the actual iOS service and app, including disconnect and
recovery. A working host API or bridge is not proof of guest support. In the
Store, verify Today and Search without sign-in separately from acquisition;
ordinary DNS, HTTPS and local IPA import are controls, not Store acceptance.
Keep one APK with a working non-root path. Only investigate an opt-in Root
enhancement per feature after isolating a permission limit; distinguish it
from missing hardware, driver support or implementation. Fall back on denial
or revocation without disrupting other features.

Cellular status must be rendered by the native iOS status bar, Control Center
and Settings from real service and network state. Never add a host-drawn label,
overlay, imitation signal bars, custom control or replacement status UI. Never
invent a carrier, signal level, radio generation, SIM or registration state.
Verify these three system surfaces separately on the device, including loss
and recovery. Record cellular internet access as a separate result.

Maintain the [feature evidence table](docs/maple-next/feature-matrix.md) when
syncing related changes. Track ASoftware and OneiOS together, pin the app and
engine separately, and distinguish author reports, code paths and same-device
results. Record the session mode, required hardware, gaps and next test for each
feature. Prefer the regular Android app and native resolution. Count local file
sharing, Android peer sharing and guest AirDrop separately. Keep full-window
frame intervals alongside active-motion statistics.

The following are **targets** for a 120 Hz device. Report what actually ran.

| Workload | Target |
| --- | --- |
| Home and Settings scrolling | 118–120 distinct frames/s each |
| App switcher / notification shade | 115–120 / 110–120 distinct frames/s |
| Routine GPU work per frame | ≤ 5 ms |
| Touch to first meaningful movement | ≤ 40 ms |
| Tap release to sustained warm animation / usable content | ≤ 80 / ≤ 300 ms |
| Active animation | P99 interval ≤ 16.67 ms, aim for zero stalls over 50 ms |
| Sustained use | Compare first and last windows over 30 minutes for degradation |

Test one variable at a time against a named baseline, preferably in ABBA order.
Record build SHA, GPU driver, wallpaper, resolution, actual panel and guest rates,
thermal state, memory pressure and sample counts. Separate cold and warm starts.
Correlate input, guest submit, GPU timing and unique presents on a common clock.
Check visible motion or content using privacy-safe recordings where appropriate.
Exclude capture gaps and mixed-rate controls explicitly. Report median and tail
latencies, repeats, large jumps and regressions. Keep the last known-good build
available for rollback. Label experimental results separately from Next builds.

## Project overview

iDroid runs the user space of an unmodified iOS firmware (`iOS 27.2.1` / `24B156` for
`iPhone14,7`) natively on arm64 Android inside an ordinary app, without root or CPU
emulation:

- **`ikernel`** (`kernel/`, C++20) stands in for XNU, trapping guest `svc #0x80` via
  `seccomp` and answering BSD syscalls, Mach traps, Mach IPC/MIG, `kqueue`/`kevent`,
  pthread workqueues, and IOKit.
- **Processes & state:** each iOS process is a Linux process (`fork`); shared kernel state
  (ports, messages, process table, surfaces) lives in one shared memory arena.
- **Firmware preparation:** `tools/fwprep` (Go) unpacks the IPSW's AEA/APFS images,
  prepares the dyld shared cache, builds the IOKit registry from the device tree, and
  initializes the Data volume.
- **Hardware rendering:** Metal runs on Android Vulkan through `reims-vgpu` + `metal2vulkan`
  (`gpu/`), falling back to CPU rendering when unavailable.

## Non-negotiable rules

- **Nothing of Apple's & license compatibility ([CONTRIBUTING.md](CONTRIBUTING.md)).**
  Never commit firmware binaries, libraries, shared cache, plists, images, device trees,
  anything extracted/decrypted/disassembled from firmware, keys/certificates, protection
  bypasses, code under a GPL-3.0-incompatible license, or code copied from Apple's APSL
  open sources (XNU, dyld, libdispatch, CF, etc.). Read Apple's open sources (e.g. under
  `work/src/`) only to understand behavior, then write clean-room code. Interface names,
  syscall/MIG numbers, and struct layouts are allowed when the file documents their origin
  (e.g. `kernel/gen/` from `tools/gen_*_names.py`).
- **License header on every new source file.** Put `SPDX-License-Identifier:` on line 1 (or
  line 2 after `#!`):
  - `GPL-3.0-or-later` everywhere by default.
  - `GPL-2.0-or-later OR LGPL-3.0-or-later` under `gpu/patches/` and `gpu/bundle/compat/`.
  - `MIT` under `tools/fwprep/aea/`.
  - Code from another project (under a GPL-3.0-compatible license) keeps its copyright and
    license notice, and the commit states where it came from.
- **DCO sign-off.** Every commit must include a `Signed-off-by:` trailer (`git commit -s`).
- **Match XNU and firmware behavior.** Judge changes by what the firmware actually does.
  Behavior that differs from XNU needs a clear reason. Vendor- or device-specific switches
  on product paths need evidence that a general fix is not possible.
- **Keep `tools/fwprep` as the single source of truth.** Both the Android app
  (`libfwprep.so`) and computer-side scripts run `tools/fwprep`. Put new shared-cache code
  patches in `codePatches` in `tools/fwprep/cache.go` (apply incrementally with
  `fwprep cache -patch-only DIR`).
- **GPU patches live in `gpu/patches/`,** a series per upstream source: unnumbered
  `<slug>.patch` files (one change a patch) listed in apply order in `gpu/patches/NAME/series`.
  Work in `work/src/reims-vgpu` and `work/src/metal2vulkan` on the branch `idroid`, where each
  patch is a commit: a new change is a new commit, a change to an existing patch a `--fixup` of
  its commit squashed in (`git rebase -i --autosquash refs/idroid/base`). Then run
  `scripts/gpu-sources.sh save` to export the patches and update `series`
  ([gpu/README.md](gpu/README.md), "The patches"). Never commit anything under `work/` or
  `build/`.
- **Android app execution model.** `app/` (`dev.idroid.panel`) is plain Java with no Gradle
  (`scripts/build-apk.sh`). The app itself can only execute binaries packaged as native
  libraries (`lib/arm64/lib*.so`); however, `adb shell run-as dev.idroid.panel` can execute
  binaries placed in `files/dev/` for fast iteration without rebuilding the APK.

## Repository map

| Path | Role |
| --- | --- |
| `kernel/` | `ikernel` (C++20 static arm64 binary): traps, BSD, Mach/IPC/MIG, VM, IOKit, IOSurface, host links; `kernel/gen/` holds generated tables |
| `app/` | Android app (`dev.idroid.panel`, plain Java + JNI, no Gradle): setup guide, boot, screen/display relay, touch, audio, IPA installer |
| `gpu/` | Hardware rendering: `gpu-host`, patches to `reims-vgpu`/`metal2vulkan`, iOS Metal bundle compat stubs, device records, GPU tests & perf scripts |
| `guest/` | iDroid code running inside iOS (arm64e, iOS SDK): speaker audio and haptics plugin (`guest/audio/`), Camera2 capture provider (`guest/camera/`), clipboard helper (`guest/clipboard/`), IPv4 DNS bridge (`guest/dns/`), IPA installer daemon (`guest/installer/`) |
| `tools/fwprep/` | Firmware preparation tool (Go + cgo LZFSE), built for both Android and host |
| `tools/` | `panel.py` (panel/audio client), `display-relay.c`, `gen_logo.py`, `gen_*_names.py` |
| `fw/` | Firmware analysis (`isa_census.py`) |
| `scripts/` | Build, deploy, boot, test, and symbolication scripts (`device.sh` defines `IDROID_TARGET`) |
| `tests/` | `tests/guest/` (arm64e iOS self-checking tests), `tests/abi/` (programs run on both XNU and ikernel, whose records must agree) and `tests/host/` (ikernel unit tests on device) |
| `docs/` | Developer documentation (`architecture.md`, `building.md`, `development.md`, `gpu/`) |
| `site/` | Project website ([idroid.run](https://idroid.run/)) |
| `spikes/` | Host capability probes (`p0probe.c`) and Camera2 stream smoke test (`camera/`) |
| `work/`, `build/` | Git-ignored working files (firmware, rootfs, `work/src/` reference repos) and build outputs |

## Quick commands

Target selection: `ANDROID_SERIAL` selects the device (default `emulator-5554`).
`IDROID_TARGET` selects where iOS lives (`shell` = `/data/local/tmp/idroid`, default;
`app` = app data dir via `run-as dev.idroid.panel` — runs tests in `files/dev/` beside a
running app without killing it or rebuilding the APK; `local` = no device, this arm64 Linux
machine with the firmware in `work/local/root`, for `run.sh`/`test-guest.sh`/`test-host.sh`).

```sh
# Build
scripts/build.sh                    # ikernel -> build/android/ikernel
scripts/build-fwprep.sh             # fwprep -> build/{android,host}/fwprep
scripts/build-camera.sh             # Camera2 guest provider -> build/camera
scripts/build-audio.sh              # speaker driver -> build/guest-audio
scripts/build-dns.sh                # DNS bridge for Network.framework -> build/guest-dns
scripts/build-installer.sh          # IPA installer daemon -> build/guest-installer
scripts/build-apk.sh                # Android APK -> build/apk/idroid.apk
scripts/build-guest.sh              # tests/guest -> build/guest (needs iOS SDK)

# Test & debug
scripts/test-guest.sh [test...]     # self-checking guest + host tests
scripts/test-abi.sh [test...]       # ABI tests: ikernel's answers against XNU's kept records
scripts/test-abi.sh xnu|record      # on a Mac: check / rewrite those records from its XNU
IDROID_TARGET=app scripts/test-guest.sh
IDROID_TARGET=local scripts/test-guest.sh   # on arm64 Linux, no device or adb
scripts/run.sh --log missing /usr/local/bin/foundation
scripts/boot.sh [ikernel args]      # boot full iOS as shell user (scripts/boot.sh stop)
scripts/demo.sh                     # install APK & open app (scripts/demo.sh stop)
scripts/sym.sh 0x18053efd8          # symbolize guest address against work/fw shared cache
```

## Gotchas (things that cost time)

- **Toybox `grep` on Android:** `a\|b` silently matches nothing. Use `grep -E 'a|b'` (and
  `-a` on logs), or pull the file and search on macOS.
- **Dumping guest stacks:** `adb shell kill -30 PID` (host PID of a guest process) writes
  every guest thread's PC and backtrace to the log; resolve addresses with `scripts/sym.sh`.
  Note: freezes the process for several seconds.
- **Guest `stderr` and `os_log`:** only reach the log with `--log trap` for programs named
  by `--only`. Add `--guest-env OS_ACTIVITY_DT_MODE=1` to route `os_log` to `stderr`.
- **Shared arena collisions:** `scripts/run.sh` under `shell` stops any booted `shell`
  system because they share the arena. Running a standalone guest beside a booted system
  requires `--scratch DIR` (done automatically by `IDROID_TARGET=app scripts/run.sh` and
  `scripts/test-gpu.sh`).
- **Slow `/proc` scans as app user:** walking all of `/proc` takes ~8 seconds on a phone
  (every other user's entry fails individually). Filter with `ps -o pid= -u $(id -u)` first.
- **Diagnosing slow boots:** a slow boot usually means a hung or crash-looping daemon, not
  heavy work. Check which daemon is restarting and watch for watchdogs at 10, 60, 240, and
  300 seconds.
- **First boot of a fresh Data volume:** migrates 49 system apps and takes minutes; on the
  emulator it runs ~3× slower if the app window is in front (every progress-bar frame crosses
  the panel link).
- **`launchd` job cache:** this firmware's `launchd` loads jobs **only** from
  `/System/Library/xpc/launchd.plist`. Dropping a plist in `LaunchDaemons` is ignored. Use
  `fwprep job` (or inspect `scripts/test-audio.sh` for temporary one-boot test jobs).
- **Code signing:** `dyld` refuses unsigned binaries inside the root; ad hoc signing
  (`codesign -s -`) is enough.

## Read more when needed (progressive disclosure)

Load only the document that matches your current task:

| When your task involves… | Read |
| --- | --- |
| Android settings, user-facing text or translations | [docs/settings-and-translations.md](docs/settings-and-translations.md) |
| `kernel/` internals, file-by-file breakdown, app internals, panel/audio links, `fwprep` pipeline | [docs/architecture.md](docs/architecture.md) |
| Toolchains, building components, `demo.sh` staging, host-side `work/` firmware layout, `fwprep` CLI | [docs/building.md](docs/building.md) |
| `ikernel` CLI flags (`--log`, `--probe`, `--poke`, `--scratch`, etc.), `files/ikernel.args`/`.run`, `IDROID_TARGET`, `panel.py`, `prepare-data.sh`, `fwprep cache -patch-only` | [docs/development.md](docs/development.md) |
| Hardware rendering (`reims-vgpu`, `metal2vulkan`, `gpu-host`, Metal bundle), GPU build/tests/FPS benchmarks, GPU debugging | [gpu/README.md](gpu/README.md) |
| GPU root-cause analyses & driver workarounds (e.g. Adreno in-place attachment reads) | [docs/gpu/README.md](docs/gpu/README.md) |
| Known user-facing bugs, device/kernel/CPU floors, GPU compatibility status | [KNOWN-ISSUES.md](KNOWN-ISSUES.md) |
| Checking a kernel behavior against real XNU, adding an ABI test, listing a deviation | [tests/abi/README.md](tests/abi/README.md) |
| License exceptions, DCO sign-off, clean-room policy, trademark rules | [CONTRIBUTING.md](CONTRIBUTING.md), [TRADEMARKS.md](TRADEMARKS.md) |
