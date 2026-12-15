# Maple-iDroid-Next on SM8850

The maintained branch is [Maple-iDroid-Next](https://github.com/FengQiuFQ/MapleDroid-Next/tree/Maple-iDroid-Next).
The first integration starts at `tiann/iDroid` revision `ead5311`. See
[AGENTS.md](../../AGENTS.md#maple-idroid-next-maintenance) for the acceptance targets.
The [feature evidence table](feature-matrix.md) tracks ASoftware and OneiOS by
runtime, hardware requirements, implementation status and same-device results.

## First integration

| Change | Origin | Scope |
| --- | --- | --- |
| Fling pacing | [#1315](https://github.com/tiann/iDroid/pull/1315) | Already upstream |
| Drag to fling | [#1616](https://github.com/tiann/iDroid/pull/1616) | Merged upstream in v0.8 as `9e96643` |
| Collection | [#1663](https://github.com/tiann/iDroid/pull/1663) | Merged upstream as `1c8ddef`; no remaining Next diff in `kernel/memobj.cpp` |
| Fragment interpolation | [#1465](https://github.com/tiann/iDroid/pull/1465) | Reuse repeated centered interpolations, now patch 0049 |
| Attachment reads | [Marne404, #1613](https://github.com/tiann/iDroid/pull/1613/commits/47687637b280054d3b12d20c7c49cc20f8fb0c67) | Restrict rasterization order and keep the barriers, now patch 0050 |
| IPA diagnostics | `3c49ee3` | Localized explanations for incomplete, incompatible and encrypted packages |
| Location | [ash-iir and wwrrj, #888](https://github.com/tiann/iDroid/pull/888) | Preserve the upstream CPU sysctl number and check IDs for collisions |
| Guest refresh | `b67ece8` | Offer an explicit 120 Hz cap while preserving Auto |
| Networking | [#1281](https://github.com/tiann/iDroid/pull/1281) and [#235](https://github.com/tiann/iDroid/pull/235) | Private DNS handling and Android Wi-Fi state for en0 |

## Verified builds

`0ac1f3a8` (upstream `6f9b268`), `8a012c82` (`4f79795`) and `4b2f6114`
(`8141997`) booted an existing iOS installation on the vivo V2505A. In-place
updates retained the Android UID, guest data and 120 Hz preference. The test package
uses an isolated app ID and display socket. The Android app, kernel, display,
GPU host, Vulkan runtime and fwprep were built locally. Guest components and
bundled driver assets came from the `7b0bd28` CI package, with the location
helper from the `3f99823` build of #888. These are Snapdragon test packages, not general release
artifacts. In particular, the last one uses the existing driver assets, not a
new build of the optional PanVK stack. Test APK SHA-256 values follow.

```text
0ac1f3a8  abbaf1f2b310abbaa43b7d932a1729ca661b87e86c9fdf1143fc4af77f7ed8d4
8a012c82  f4523b12b20314c2bdcb9cd247740d10e5fd6b3c5c4a961bdf7b1ce4491816e7
4b2f6114  d170a68323c6265466f1614fa40efb542203af357c932c0d5e31581737bd80cc
```

- Replayed 46 metal2vulkan patches (47 after #1650) and 25 reims-vgpu patches. Checked APK signatures,
  ZIP integrity and 16 KiB ELF load alignment with NDK r29. Ten interpolation
  and pull-model tests and 14 desktop GPU rendering checks passed. Khronos
  validation layers and the native macOS Metal checks were unavailable here.
- The initial device checks passed `memobjtest` (64), `regiontest`, `plainformtest`,
  `torchtest`, `sensorstest` (7) and nine selected fwprep tests. After #235,
  `wifitest`, `socktest`, `iokittest`, `torchtest`, `sensorstest`, 12 selected
  fwprep tests and eight Java test programs passed. The first two APKs
  have identical display and GPU binaries.
- `4b2f6114` includes upstream #1650 as 0045. Replaying 0047 preserved both
  `in_place_unflagged` and the new `bind_graphics(&self.core, pipeline)` call.
  Rebuilt the host, release runtime, helper, kernel and APK. Repeated the 10 + 14
  GPU checks and eight Java tests. All ten Android host suites passed: `msgtest`,
  `regiontest`, `iokittest`, `iosurfacetest`, `memobjtest` (64), `sensorstest`,
  `wifitest`, `torchtest`, `socktest` and `plainformtest`. The root shell skipped
  one permission case. All 15 selected fwprep tests passed as the app UID.
- A real location fix reached ikernel. With Android Wi-Fi off, the guest bridge
  reported off and idle with an effective IPv4 address. Check location in a guest
  app, permission withdrawal, live Wi-Fi handover, Music and the Store separately.

## Device measurements

Android 17, Adreno 840 system driver (`vulkan.adreno.so`), native 1170 × 2532
guest, 1440 × 3168 panel, moving wallpaper and normal Android thermal controls.
The guest requested 120 Hz except for the Auto comparison. The panel can switch
to 60 Hz at idle. Keep raw video, logs, identity data and firmware local.

### Merged build comparison

One pass per build on the same V2505A, in order: `2b550d78`, then `534ea5e7`
with [#1](https://github.com/FengQiuFQ/MapleDroid-Next/pull/1),
[#2](https://github.com/FengQiuFQ/MapleDroid-Next/pull/2) and
[#3](https://github.com/FengQiuFQ/MapleDroid-Next/pull/3). Existing app data retained.
The 120 Hz runs had different Android thermal levels (1 and 2). No memory
pressure or content-motion trace was collected. These are observations of
distinct SurfaceFlinger present timestamps, not a per-PR effect or unique images.

| Window | Before | Merged |
| --- | ---: | ---: |
| 12 alternating swipes, presents / s | 582 / 111.2 Hz | 581 / 111.1 Hz |
| Alternating swipes, P99 / max interval (ms) | 24.91 / 41.52 | 18.36 / 58.12 |
| Enter switcher, max interval (ms) | 107.97 | 33.23 |
| Switcher left / right, max interval (ms) | 8.31 / 16.61 | 8.35 / 8.31 |
| Open card, command end to sustained presents (ms) | 173.5 | 155.0 |
| First warm Settings launch, max interval (ms) | 149.54 | 166.16 |

From command start through command end plus 150 ms for swipes, 720 ms
for taps, or 120 ms after the last alternating swipe. Sustained means
the start of ten presents with every gap below 21 ms. Command end is not
finger release. Both first Settings opens ran at 60 Hz and are excluded.
Repeat at matched thermal levels with actual movement and touch times:
the merged build still has a reversal gap over 50 ms.

### Camera scaling

On V2505A the isolated 2× NV12 centre crop (640 × 360 to 1280 × 720)
compared `8ae90dd` and `1537ca40` in ABBA order. The 10th sorted duration
of 20 calls after three warmups was 2417 / 270 / 235 / 3414 µs; the 19th
was 5445 / 924 / 850 / 10816 µs. Thermal levels were 0 / 1 / 1 / 1.
Output matched in 1,600 zoom and 1,600 general transform comparisons.
This measures CPU scaling, not GPU time or camera-to-screen latency.
Check frame identities during recording against preview alone.

### Cellular service boundary

With Wi-Fi off, both builds in the merged comparison passed guest DNS and
HTTPS over Android's validated cellular uplink. A separate no-permission
Android app received packet registration, network technology, data connection
and signal callbacks and read a known SIM state twice. It was removed without
restarting Next. No subscriber identity or location is required by that test.

On Android 13+ the foreground phone panel publishes the route hint only
on a cellular IPv4 default. Android 14+ also has an independent
[active-line lease](feature-matrix.md#cellular-provider-boundary-offline-tests-only)
while Wi-Fi is in use. The watcher binds to the active data subscription and
requires exactly one PS/WWAN record. Bit 7 in the network-v4 flags records
positive confirmation; clear also covers missing, ambiguous or retired
observations. A change refreshes the guest NECP interface generation even
at the same address. It never decides reachability, cost, radio technology
or signal quality. The snapshot can outlive its writer: it is a path change
hint, not a live telephony API. The callback and NECP tests are offline.

In the original 24B156 launch cache, the two mutually exclusive CommCenter
jobs share 13 service names including `com.apple.commcenter.coretelephony.xpc`.
The cellular job has three more. No job in the prepared cache provides any
of these endpoints. [Job filtering](../../tools/fwprep/launchd.go) excludes
both variants and the mobile helper. The [device tree](../../tools/fwprep/registry.go)
also omits the modem. Restoring just the noncellular job would not establish
radio service. The [OneiOS SM8850 experiment](https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/cellular.md#L270-L284)
targets a different handset in exclusive takeover mode. Test the native
status bar, Control Center and Settings independently on loss and recovery.

For a guest sharing the system bootstrap namespace, run `ctlookup lookup-ct`,
`ctlookup lookup-cc`, `ctgetter getter` and `ctgetter observe` separately.
The last command arms the public [CoreTelephony notification](https://developer.apple.com/documentation/coretelephony/ctserviceradioaccesstechnologydidchangenotification)
before the first read and watches for two seconds. Exit 0 requires local
delivery and a nonempty second read, not just stale initial data. A nil
refresh exits 24 and an empty one 26. Exit 27 means a quiet window,
28 an incomplete observation, 10 no bootstrap and 124 a whole-process timeout.
Neither a send right nor a notification proves a live reply. Do not infer a
packet registration failure from silence in this radio technology test.
The missing link is a provider contract binding real data service state and
its withdrawal to the guest's subscription context, not a network route flag.

### Settings scroll

On `b67ece8`, both settings used the same APK, a measured 120 Hz panel and
thermal status 1. Two recordings per condition, six swipes per recording,
in Auto/Auto/120/120 order. Repeat the blocks in reverse order to check drift.

| Measure | Auto (144 Hz guest) | 120 Hz guest |
| --- | ---: | ---: |
| Large inertia steps / scored centers | 119/600 | 1/600 |
| Held inertia slots / slots | 8/720 | 4/720 |
| Mean absolute local step error | 27.835% | 2.545% |
| Held slots during dragging | 27 | 13 |
| Large steps during dragging | 23 | 7 |
| Estimated first movement median / P90 (ms) | 56.70 / 65.15 | 56.65 / 64.09 |

From the top of Settings, swipe at x=730, y=2625 to 810 and back, 250 ms per
swipe, resting 1.95 s after each. Repeat three times. Align a 720 × 1584
recording with unique panel timestamps, accounting for the recorder's one-tick
lead. Track the central list vertically. Estimate DOWN by subtracting gesture
duration from injector completion. The release proxy is injector completion.
These estimates include timing error. The 40 ms touch target remains open.

The [CSV files](cadence/) hold 60 signed vertical pixel steps per row starting
100 ms after the release proxy. Each interior step is divided by its centered
11-slot mean. Ignore windows with unknown steps or mean magnitude below 0.45 px.
Count ratios over 1.5 as jumps. Average absolute deviations from 1 using the
per-swipe percentages rounded to two decimals, weighted by valid centers. Count
sub-0.45 px slots bracketed by same-direction motion as holds. To recompute the
three inertia metrics from the repository root with Python 3, run

```sh
cd docs/maple-next/cadence
python3 -B -m unittest test_cadence
python3 -B cadence.py next-144-steps.csv next-120-steps.csv next-4b2f6114-steps.csv
```

At `0ac1f3a8`, five fixed-rate swipes had zero jumps in 250 centers, two holds
in 300 slots and 2.79% error. The first swipe switched from 60 to 120 Hz and was
excluded. At `8a012c82`, six swipes without video showed 355 unique presentation
timestamps over six 500 ms windows. Content repeats require video to detect.
Outside this window a return to the top at 120 Hz on `b67ece8` had a 92 ms
video gap and a matching 91.35 ms panel gap near release +644 ms.

The `4b2f6114` recording passed the fixed-rate check on all six swipes. It had
0/300 jumps, 4/360 held slots, 1.767% error and estimated onset of 53.35 ms
median (63.7 ms P90). On one return toward the title, both streams still show
a gap of about 42 ms. Check individual tails even when aggregate cadence looks
good. Thermal status was 2, compared with 1 for the preceding recordings.

For rapid reversals on `4b2f6114`, the 12-swipe sequence below at thermal
status 1 produced 11 direction changes on a fixed 120 Hz panel. Estimated
DOWN to first opposite movement was 56.8 ms median and 62.9 ms P90. The gap
from last old to first new motion was 34.1 ms median and 42.4 ms P90. All
22 endpoints were within 1 ms of a panel timestamp after clock alignment.
Exclude idle recorder lead-in and tail when checking the clock: across the
562 samples from first command start to last command end +100 ms the median
and P95 distances to the nearest presentation were 0.22 and 0.98 ms.

### App launch and switching

On the regular builds, timing starts at injector completion. The first clear
Settings list required three consecutive video samples paired with presentation
timestamps. Compare two disjoint list regions with the final frame, allowing
a vertical offset in the lower region. Require normalized correlation ≥0.90
and contrast ≥30% in both. This measures visible content. Input readiness and
cold vs warm process residency still need independent confirmation.

| Build | Clear list in three runs (ms) | Median (ms) |
| --- | --- | ---: |
| `0ac1f3a8` | 453.9, 408.4, 406.2 | 408.4 |
| `8a012c82` | 439.8, 417.4, 449.0 | 439.8 |
| `4b2f6114` | 439.1, 447.8, 410.4 | 439.1 |

The first attempt after #235 ran at 60 Hz and the page detector missed the
changed row layout. Exclude it. The new detector checks the shifted General
icon. A Clock title match also needed rechecking before continuing. These
small samples use separate sessions. The difference cannot isolate #235.

For each gesture, deduplicate panel timestamps and take the largest adjacent
interval from command start through 150 ms after command completion. The longer
window ends 1200 ms after completion and may include idle time. A dash means
fewer than two presentations. The first two builds ran at thermal status 1, the third at 2.

| Action | `0ac1f3a8` short / long (ms) | `8a012c82` short / long (ms) | `4b2f6114` short / long (ms) |
| --- | ---: | ---: | ---: |
| Enter switcher | 58.15 / 58.15 | 91.34 / 91.34 | 74.73 / 74.73 |
| Swipe left | 8.31 / 33.22 | 16.61 / 49.83 | 16.60 / 33.21 |
| Swipe right | 16.61 / 33.22 | 16.61 / 49.83 | 8.31 / 33.22 |
| Tap Settings card | 24.92 / 24.92 | — / 41.53 | 24.92 / 24.92 |
| First shade pull in the sequence | 174.34 / 273.88 | 174.35 / 174.35 | 182.64 / 182.64 |
| First close | 91.33 / 91.33 | 33.20 / 41.50 | 24.90 / 41.50 |

At `8a012c82`, card selection took 120.2 ms to the first presentation and
153.5 ms to start a sequence of ten with gaps ≤20 ms. At `4b2f6114` the same
proxies were 124.7 and 149.6 ms. Recheck this with actual
input events and visible content before comparing against the 80 ms target.

### Notification shade

The three `8a012c82` pulls without GPU tracing had short-window maxima of
174.35, 41.52 and 149.49 ms. Closes measured 33.20, 24.90 and 24.91 ms. On
`0ac1f3a8` two further untraced pulls at thermal status 0 reached 116.19 and
107.96 ms. On `4b2f6114`, short-window pulls reached 182.64, 132.85 and 58.11 ms,
with 3, 2 and 1 gaps above 50 ms respectively. The three closes peaked at
24.90, 41.50 and 33.22 ms. No notification images were recorded.

For attribution only, restart `0ac1f3a8` with [draw summaries and trip logging](../../gpu/README.md#finding-out-what-happens)
and a short `REIMS_VGPU_TRACE` capture. Align the RAW and MONOTONIC clocks with
paired reads around the gesture. Intersect the union of recorded GPU intervals
with each longest panel gap. Cross-check `cbdone` with the device-wide trip
records. The first pull crossed a refresh-rate change, so keep it separate.

| Pull | Full-size Mercury six-draw commands | Median GPU time (ms) | Longest panel gap (ms) | Recorded GPU overlap (ms) |
| --- | ---: | ---: | ---: | ---: |
| First, mixed rate | 54 | 7.0 | 489.82 | 317.54 |
| Repeat 1 | 85 | 7.0 | 149.49 | 36.50 |
| Repeat 2 | 75 | 7.0 | 132.87 | 58.63 |

The two repeat gaps began with 108.7 and 73.7 ms without recorded GPU work.
The input command can start before actual contact. Measure true DOWN, guest
submission and CPU waits before assigning this time. Check the head of the
animation separately from steady-state wallpaper cost. The latter already
consumes most of the 8.33 ms budget. Diagnostic logging can add overhead.

### Native interpolation experiment (not enabled)

One experimental APK based on `8a012c82` replaced only the Vulkan runtime.
An opt-in switch allowed native interpolation on the measured Qualcomm driver
for eligible 2× MSAA fragment shaders, with a separate cache. Explicit sample,
centroid and mixed interfaces kept the normal path. Use the same wallpaper,
`--trace`, a restart before each block and three pull/close pairs per block.
A uses explicit center reads with reuse. B permits native interpolation.

| Block | Thermal status on repeats | Median Mercury GPU ms per repeat pull | Median panel gap ms per pull | Maximum panel gap ms per pull |
| --- | ---: | --- | --- | --- |
| A1 | 1 | 7.00, 6.95 | 16.60, 16.60 | 166.12, 224.24 |
| B1 | 2 | 1.50, 1.50 | 8.30, 8.30 | 149.50, 74.75 |
| B2 | 2 | 2.00, 1.90 | 12.45, 8.30 | 224.19, 190.99 |
| A2 | 1 | 6.90, 7.00 | 16.60, 16.60 | 58.12, 132.88 |

Each first pull crossed 60 → 120 Hz and was excluded from repeat measurements. A cooling
limit interrupted the series after B2. The same experimental APK was reinstalled
after cooling for A2. Across repeats, the median full-size wallpaper command
fell from 7.0 ms (270 commands) to 1.8 ms (338). The number of short-window
panel gaps over 50 ms was 4 vs 8. The thermal imbalance prevents an end-to-end
claim. Retain the default pending a matched-temperature comparison, precision
checks at edges, and first-pull profiling. The shipped APK excludes the switch.

### Earlier FrameLab experiments

The private instrumented builds below differ from the complete Next package.
Use these component measurements to select follow-up tests.

| Scenario | Observations | Limits |
| --- | --- | --- |
| Mercury wallpaper | In three pull-downs per build, median GPU time for the six-draw full-size command fell from 15.6 ms in v9 to 1.5 ms in v14 each time. Closing medians were 15.2/15.2/15.2 and 1.5/1.5/1.8 ms. | v14 added #1613. This covers wallpaper work only. The first pull still stalled and one panel capture had a gap. |
| Rapid reversals | In v15, baseline vs a short commit bridge gave 10/11 vs 0/22 merged presentations, 10/11 vs 4/22 jumps and 33.22 vs 25.43 ms median last-old to first-new motion. | New DOWN to movement remained 68.50 vs 68.74 ms. One baseline recording included a 60 Hz poll and was excluded from the fixed-rate comparison. |
| Settings launch | A real cold-start recording showed a list at about 1.15 s and settled near 1.62 s after release. An Ethernet row appeared after the initial list. | A highlight, placeholder or early animation can precede usable content. Cold and warm results need separate samples. |
| Memory precreation | v16 enabled/disabled/disabled/enabled gave 147.56/164.76/181.28/148.19 ms to first card presentation and 197.42/206.30/222.84/189.75 ms to sustained presentation. | Thermal levels differed. No slow open preceded the first swap. Exclude one extra failed switcher entry. |

The second Settings launch produced 13 serial render pipeline requests in one
frame on each run below. v17 timed each stage. v18 deferred the content digest.

| Run | Request round trips (ms) | Pipeline work (ms) | Swap interval (ms) | Panel interval (ms) |
| --- | ---: | ---: | ---: | ---: |
| 17 A | 21.61 | 19.94 | 39.41 | 49.84 |
| 18 B | 12.51 | 10.21 | 24.72 | 33.23 |
| 18 B | 13.21 | 11.55 | 30.13 | 41.53 |
| 17 A | 22.03 | 20.46 | 36.61 | 41.53 |

Digest work took 5.25 and 5.48 ms on v17. Each v17 trace had one inconsistent
stage counter outside the selected requests. All 26 selected counters passed.
One pair had equal panel intervals. Repeat against uninstrumented v13 before
attributing launch improvements to deferred work.

Neither the reversal bridge nor the pool of precreated files is enabled by these
first integration commits. Test them independently. A 280 ms backing-file wait
overlapped 33 guest swaps and 32 panel updates during one shade close. Check the
critical thread and the union of overlapping waits before assigning a frame cost.

## Reproduction

1. Build the two revisions using [the build guide](../building.md). Pin firmware,
   driver, resolution, brightness, wallpaper and refresh rates. Record start and end
   temperatures, thermal levels and memory pressure. Alternate A/B/B/A and repeat
   without video. Discard interrupted gestures and retain their failure counts.
2. Open Clock, go Home, open Settings, enter the switcher, swipe left and right,
   select the Settings card and go Home. Pause 1.5 s between actions. Measure taps
   from actual UP to the first new submission seen on screen and to the start of
   ten consecutive distinct presentations with gaps at most 20 ms. Check list
   visibility independently. Report failed opens separately.
3. In Settings, use single-finger vertical swipes at x=730. Repeat the following
   sequence three times. The tuples give start Y, end Y, duration and pause in ms
   on this panel. Measure actual DOWN and UP because the injector adds latency.

   ```text
   (2570,1320,212,180) (1240,2430,240,200) (2500,1010,170,120) (1010,2370,205,200)
   ```

   Align monotonic input, swap, transaction and panel times. Match list content in
   the center of each recording. Count old-direction steps larger than 1.5 times
   the preceding six-frame median and count transactions sharing a presentation.
   Keep the first opposite step over two recording pixels as the motion onset.
4. With the same moving wallpaper, pull down from the top left for 560 ms and
   close from the bottom for 313 ms. Repeat three times. Collect numerical times
   only. Keep notifications private. Report GPU time separately from unique visible
   frames, active-interval P99 and stalls exceeding 50 ms.

For an SDK build with generated `R` and app classes in `build/apk/classes`, use
the platform `android.jar` selected by `scripts/build-apk.sh` as `JAR`.

```sh
mkdir -p build/next-tests
cp="build/apk/classes:$JAR"
javac --release 8 -cp "$cp" -d build/next-tests \
  tests/android/{ScrollPacingTest,InstallHistoryTest,PhoneDisplayTest,NetworkReportTest,GpuDriverTest}.java \
  tests/host/{InstallJobsTest,IpaSpaceTest,NetworkSummaryTest}.java
for test in ScrollPacingTest InstallHistoryTest PhoneDisplayTest NetworkReportTest GpuDriverTest \
            InstallJobsTest IpaSpaceTest NetworkSummaryTest; do
  java -cp "build/next-tests:$cp" "dev.idroid.panel.$test" || exit 1
done
```

### CPU scheduling during a display gap

Compare one change at a time against its parent. The slot cursor, panel
reader, targeted GPU replies and capped hint session are separate commits.
Use the same named-thread instrumentation on both sides for attribution.
The panel receiver is named panel-input and GPU connection threads are
gpu-channel. Identify the connection carrying each present by thread id.

Capture one active 10-second interval per run with Android Perfetto. Start
the gesture as capture begins. Keep raw traces local as they can contain
process names from other apps. Use the Perfetto trace processor on the host.

```sh
mkdir -p build/gpu
adb shell -T perfetto --txt -c - -o - <gpu/perf/cpu-gaps.pbtxt >build/gpu/cpu.perfetto-trace
trace_processor -q gpu/perf/cpu-gaps.sql build/gpu/cpu.perfetto-trace >build/gpu/cpu-gaps.csv
```

Review the 20 longest gaps above 16.67 ms between display frames carrying
the same panel layer. Exclude idle periods, thermal transitions, trace loss
and mixed-rate samples. Compare with the SurfaceFlinger latency run from
`gpu/perf/drag.sh`. FrameTimeline may omit native layers on some builds.
An empty result is inconclusive. Check the layer name and scheduler events.

Each row clips one matching thread to a gap. Compare `covered_ms` with
`gap_ms` before interpreting a row. `running_ms` measures CPU execution.
`ready_ms` counts runnable time awaiting a CPU, including preemption. The longest individual
ready slice is shown separately in `max_ready_slice_ms`.
`sleeping_ms` includes interruptible and uninterruptible sleep. Check the
specific wakeup or fence before attributing it to the GPU. Threads overlap,
so their totals cannot be added to obtain frame cost. Inspect the thread
ids in the trace, especially when several processes use the same names.

## Next tests

1. Separate input dispatch, first guest composition and texture creation during
   the initial shade gap. Profile subsequent GPU work under matched heat.
2. Measure warm and cold Settings separately with a verified process lifetime,
   first interactive content, and the 13-request pipeline burst. Recheck rapid
   reversals and the title transition against the same build without recording.
3. Compare the first and last windows of a 30-minute run. Repeat with official
   iDroid and a compatible reference at matched quality before claiming parity.
   Check guest location, Music and Store functionality as separate end-to-end tasks.

## Reference implementations

ASoftware documents [72–76 FPS at native size and 92–96 FPS with reduced rendering](https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/engine/runtime/xnuhost/src/config.c#L611-L623)
for Settings inertia on the Galaxy S25 Ultra. Its [display writer](https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/engine/runtime/xnuhost/src/display.c#L214-L220)
can run at 120 Hz. Verify the final presentation rate and motion separately.
The [OneiOS Galaxy S26 configuration](https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/s26.md#L116-L118)
needs a matched-duration comparison. Keep the AHardwareBuffer path for the Android
app and measure the queue, GPU, fence and panel stages separately.

The [ASoftware app documentation](https://github.com/FengQiuFQ/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/README.md#L174-L182)
records catalog browsing. The [limitations](https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/README.md#L108-L109) include sign-in, downloads and purchases.
For Next, check DNS, HTTPS, anonymous catalog access, normal download, installation
and first launch as separate steps. Test local IPA import with a developer-provided
build. A local import gives no evidence about a store download.
