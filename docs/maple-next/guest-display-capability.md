# Guest display refresh capability

The report on Next `91bbdf2f` is that a game's graphics menu offers at most
60 FPS. A read-only host check found the built-in display at 1440 × 3168,
120 Hz, with 144/120/90/60 Hz modes. This is a capability investigation;
neither the panel mode nor that menu measures distinct game frames.

## Source boundary and correction

`Gpu.options()` selects a boot rate from the Android display's supported modes
at the current resolution, the system peak limit, the user's refresh preference,
and the small-GPU ceiling. Only an unset preference now defaults to the
hardware-bounded 120 Hz option. A saved Auto, 120, 60 or 30 and the legacy
60 Hz switch retain their meanings. A 60/90 Hz display is not advertised as
120 Hz. A missing display does not manufacture a high rate. Battery saver's
temporary window/layer cap and subsequent recovery remain in `PanelView`.

`kernel/main.cpp --refresh` supplies both `hostlink::g_refresh_hz` and
`CA_HEARTBEAT_RATE`. The latter is inherited by guest processes. The same
`g_refresh_hz` supplies the panel-link rate and the GPU present period in
`iokit::present()` (`1e9 / hz` nanoseconds). This change retains that single
boot-time clock source, all shared-event waits and existing touch pacing.

The missing publication was in `iokit::sync_display_timing()`:

- The phone shim has no `TimingElements`, so the old early `continue` skipped
  refresh publication entirely.
- The existing path wrote `IOMFBDisplayRefresh` as a scalar Hz value. The
  interface is a six-field dictionary of minimum/maximum/step intervals in
  32.32 seconds and Mach absolute ticks.
- Publication now precedes the optional timing-mode update. At 120 Hz, the
  interval is `35791394` in 32.32 seconds and `200000` ticks of the guest's
  24 MHz clock, **not** `8333333` Android nanoseconds. The minimum equals the
  maximum and the step is zero: this fixed virtual session does not claim
  hardware adaptive-sync support. Existing Android dynamic-mode tracking,
  power/thermal caps and ADPF messages remain independent.

The CPU-display launch path, including the services-only GPU host, calls
`Gpu.limitedRate()` from `Kernel` instead of the hardware renderer's options.
It previously omitted `--refresh` whenever the chosen ceiling equalled or
exceeded the screen allowance. On a 120 Hz screen the new default 120 therefore
fell back to ikernel's 60 Hz default; a 30 Hz screen selected at 30 did as well.
For a selected ceiling, pass its minimum with the hardware/system allowance
whenever known, including equality. Explicit Auto and the legacy uncapped
choice retain the CPU path's previous default. CPU consent, safe-boot policy,
services-only selection and custom command-line override ordering are unchanged.
This corrects a launch parameter, not CPU rendering throughput or the reported
game's menu: the fully GPU-rendered path did not use this faulty helper.

The existing generated MobileGestalt cache policy is unchanged. An earlier
revision included refresh in its geometric cache marker, but there is no
runtime evidence that a cached frame-rate answer causes this report. That
speculative invalidation and its additional cleanup trigger were withdrawn
after review. No capability answer, device identity, app setting or user data
is rewritten. Future cache work requires an actual observed stale answer.

The protocol field names/units are independently corroborated by
[Asahi's display investigation](https://asahilinux.org/2021/08/progress-report-august-2021/)
and the read-only consumer in
[RetroArch's Apple display server](https://github.com/libretro/RetroArch/blob/master/gfx/display_servers/dispserv_apple.m).
No implementation was copied. The OneiOS display handoff also separates
framebuffer refresh attributes from MobileGestalt answers; its hosted-kernel
driver and on-device status are not proof of Next behavior.

## What this does not establish

The firmware identity remains `iPhone14,7`. There is no global Pro-model
substitution, MobileGestalt answer injection, game plist edit or forced
120 FPS application preference.

Apple documents three separate app-facing concerns:
[`UIScreen.maximumFramesPerSecond`](https://developer.apple.com/documentation/uikit/uiscreen/maximumframespersecond),
the per-app `CADisableMinimumFrameDurationOnPhone` opt-in, and the app's
`CADisplayLink.preferredFrameRateRange` request. See
[Optimizing iPhone and iPad apps to support ProMotion displays](https://developer.apple.com/documentation/quartzcore/optimizing-iphone-and-ipad-apps-to-support-promotion-displays).
Fixing the framebuffer's capability publication is not evidence that a
particular game will unlock a mode, or that a game with a 120 option delivers
120 distinct frames. A game-specific policy remains unknown until queried.

## Cloud regression

Run `python3 -B tests/host/test_guest_refresh.py` on GitHub Actions. It compiles
the real Java boot option/selection methods and C++ registry publication,
checks 30/60/90/120/144/240 Hz and guest tick units under ASan/UBSan, retains
explicit preferences, checks the small floor/system cap/external display,
and retains explicitly saved legacy capped and uncapped choices. With
`--baseline 91bbdf2f409aed8a0dbd2cbe0a67a2e28f14b7de`, the same assertions must
reproduce the missing phone dictionary and uncapped fresh preference
separately. The former synthetic cache-signature assertion was not evidence
of an actual stale UIKit/MobileGestalt answer and is no longer a claimed defect.

`--cpu-baseline 22e2a0e6310cde3146e1c5ed11e65e3e4661ab69` independently reproduces
the equal-120 CPU launch omission. The candidate compiles the real limit
helper and `Kernel` CPU-display condition/argument block, checks equal and
lower panel limits, services-only/no-host paths and the unchanged GPU controls,
explicit Auto/legacy choices, system caps, idle LTPO and external/missing screens.

The standard firmware guest test runs `mainpanel` at the default 60 Hz and
explicit 30/90/120 Hz. It reads the property through real guest IOKit and
CoreFoundation, checks its types/units against `mach_timebase_info`, and also
checks the framebuffer framework's main-display query. This does not start
a window server or test UIKit. Existing live-refresh and reversal contracts
run separately, as does the normal Android source build.

## Coordinated device acceptance

Keep the already verified `91bbdf2f` package as the control. Rebuild app/Java
and ikernel together in the next coordinated candidate; no Rust library,
GPU series, firmware patch or wire-format change is required. The optional
`tests/guest/displaycaps.m` report is built by `scripts/build-guest.sh` in
Actions and is **not** an automatic boot job or part of normal startup.

1. With no saved refresh choice, record host active/supported rates, selected
   `--refresh`, the panel-link rate and the six guest refresh fields. Expect
   120 on this hardware. Repeat with saved 60 and 30, then restore the user's
   original choice. Explicit Auto may select 144 if the system permits it.
2. After the window server is serving real frames, launch the optional report
   through the **existing guest session's** normal process/launchd path. Supply
   only the intended game's `Info.plist` path if inspecting that game's opt-in.
   Do not start a second root ikernel or an isolated scratch guest and treat
   its absent window server as a UIKit result. Record `UIScreen` maximum,
   `CADisplay` maximum/minimum/heartbeat/current-mode rate, the unchanged model,
   and both the probe's and inspected app's opt-in. The tool queries UIKit
   in its own process; passing a game's plist does not execute that game's
   capability-query path or make the tool inherit that game's preferences.
   Missing MobileGestalt question names mean unknown,
   not false. The report only reads a small allowlist and changes no settings.
3. Record the game's **available graphics options** before/after a normal
   game relaunch, separately from the screen capability and observed cadence.
   If UIKit reports 120 but the menu remains 60, retain the report and identify
   the game's actual subsequent query; do not infer a model whitelist from
   the model string alone. If UIKit stays 60, the next boundary is the render
   server's read/application of the refresh dictionary.
4. For a game which requests high refresh, measure CADisplayLink callbacks,
   Metal submits, unique rendered content and actual presents separately at
   matched quality/thermal state. Check saver on/off, background/foreground,
   rotation, rapid reverse/lift gestures and explicit 60 Hz. Do not report
   a 120 Hz panel or repeated presents as 120 game FPS.
5. In an already permitted CPU-display test, check no-host and services-only
   boot commands at a 120 Hz allowance and selected 120. Verify `--refresh 120`
   and the guest's reported beat, then repeat explicit 30 on a 30 Hz allowance,
   explicit 60, and Auto's existing CPU default. Save/restore the user's choices
   normally; do not clear preferences or infer 120 distinct CPU-rendered frames.

Source, cloud checks, merge and device acceptance are separate records.
Rollback the focused merge with `git revert -m 1 -s <merge>` and rebuild app
and ikernel together, retaining preferences and guest data.
