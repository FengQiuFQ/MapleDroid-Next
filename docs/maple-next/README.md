# Maple-iDroid-Next on SM8850

The maintained branch is [Maple-iDroid-Next](https://github.com/FengQiuFQ/iDroid/tree/Maple-iDroid-Next).
The first integration starts at `tiann/iDroid` revision `ead5311`. See
[AGENTS.md](../../AGENTS.md#maple-idroid-next-maintenance) for the acceptance targets.
The [feature evidence table](feature-matrix.md) tracks ASoftware and OneiOS by
runtime, hardware requirements, implementation status and same-device results.

## First integration

| Change | Origin | Scope |
| --- | --- | --- |
| Fling pacing | [#1315](https://github.com/tiann/iDroid/pull/1315) | Already upstream |
| Drag to fling | [#1616](https://github.com/tiann/iDroid/pull/1616) | Preserve the pending commit for a live, matched-rate drag |
| Collection | [#1663](https://github.com/tiann/iDroid/pull/1663) | Stream mapping names and abandon an incomplete scan |
| Fragment interpolation | [#1465](https://github.com/tiann/iDroid/pull/1465) | Reuse repeated centered interpolations, patch 0045 |
| Attachment reads | [Marne404, #1613](https://github.com/tiann/iDroid/pull/1613/commits/47687637b280054d3b12d20c7c49cc20f8fb0c67) | Restrict rasterization order and keep the barriers, renumbered to 0046 |
| IPA diagnostics | `3c49ee3` | Localized explanations for incomplete, incompatible and encrypted packages |
| Location | [ash-iir and wwrrj, #888](https://github.com/tiann/iDroid/pull/888) | Preserve the upstream CPU sysctl number and check IDs for collisions |
| Guest refresh | `b67ece8` | Offer an explicit 120 Hz cap while preserving Auto |
| Networking | [#1281](https://github.com/tiann/iDroid/pull/1281) and [#235](https://github.com/tiann/iDroid/pull/235) | Private DNS handling and Android Wi-Fi state for en0 |

## Verified builds

`0ac1f3a8` (upstream `6f9b268`) and `8a012c82` (upstream `4f79795`) both booted
an existing iOS installation on the vivo V2505A. The second in-place update
retained the Android UID, guest data and 120 Hz preference. The test package
uses an isolated app ID and display socket. The Android app, kernel, display,
GPU host, Vulkan runtime and fwprep were built locally. Guest components and
bundled driver assets came from the `7b0bd28` CI package, with the location
helper from the `3f99823` build of #888. Test APK SHA-256 values follow.

```text
0ac1f3a8  abbaf1f2b310abbaa43b7d932a1729ca661b87e86c9fdf1143fc4af77f7ed8d4
8a012c82  f4523b12b20314c2bdcb9cd247740d10e5fd6b3c5c4a961bdf7b1ce4491816e7
```

- Replayed 46 metal2vulkan and 25 reims-vgpu patches. Checked APK signatures,
  ZIP integrity and 16 KiB ELF load alignment with NDK r29. Ten interpolation
  and pull-model tests and 14 desktop GPU rendering checks passed. Khronos
  validation layers and the native macOS Metal checks were unavailable here.
- The initial device checks passed `memobjtest` (64), `regiontest`, `plainformtest`,
  `torchtest`, `sensorstest` (7) and nine selected fwprep tests. After #235,
  `wifitest`, `socktest`, `iokittest`, `torchtest`, `sensorstest`, 12 selected
  fwprep tests and eight Java test programs passed. The previous and new APKs
  have identical display and GPU binaries.
- A real location fix reached ikernel. With Android Wi-Fi off, the guest bridge
  reported off and idle with an effective IPv4 address. Check location in a guest
  app, permission withdrawal, live Wi-Fi handover, Music and the Store separately.

## Device measurements

Android 17, Adreno 840 system driver (`vulkan.adreno.so`), native 1170 × 2532
guest, 1440 × 3168 panel, moving wallpaper and normal Android thermal controls.
The guest requested 120 Hz except for the Auto comparison. The panel can switch
to 60 Hz at idle. Keep raw video, logs, identity data and firmware local.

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
python3 -B cadence.py next-144-steps.csv next-120-steps.csv
```

At `0ac1f3a8`, five fixed-rate swipes had zero jumps in 250 centers, two holds
in 300 slots and 2.79% error. The first swipe switched from 60 to 120 Hz and was
excluded. At `8a012c82`, six swipes without video showed 355 unique presentation
timestamps over six 500 ms windows. Content repeats require video to detect.
Outside this window a return to the top at 120 Hz on `b67ece8` had a 92 ms
video gap and a matching 91.35 ms panel gap near release +644 ms.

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

The first attempt after #235 ran at 60 Hz and the page detector missed the
changed row layout. Exclude it. The new detector checks the shifted General
icon. A Clock title match also needed rechecking before continuing. These
small samples use separate sessions. The difference cannot isolate #235.

For each gesture, deduplicate panel timestamps and take the largest adjacent
interval from command start through 150 ms after command completion. The longer
window ends 1200 ms after completion and may include idle time. A dash means
fewer than two presentations. Both runs were at thermal status 1.

| Action | `0ac1f3a8` short / long (ms) | `8a012c82` short / long (ms) |
| --- | ---: | ---: |
| Enter switcher | 58.15 / 58.15 | 91.34 / 91.34 |
| Swipe left | 8.31 / 33.22 | 16.61 / 49.83 |
| Swipe right | 16.61 / 33.22 | 16.61 / 49.83 |
| Tap Settings card | 24.92 / 24.92 | — / 41.53 |
| First shade pull in the sequence | 174.34 / 273.88 | 174.35 / 174.35 |
| First close | 91.33 / 91.33 | 33.20 / 41.50 |

At `8a012c82`, card selection took 120.2 ms to the first presentation and
153.5 ms to start a sequence of ten with gaps ≤20 ms. Recheck this with actual
input events and visible content before comparing against the 80 ms target.

### Notification shade

The three `8a012c82` pulls without GPU tracing had short-window maxima of
174.35, 41.52 and 149.49 ms. Closes measured 33.20, 24.90 and 24.91 ms. On
`0ac1f3a8` two further untraced pulls at thermal status 0 reached 116.19 and
107.96 ms. No notification images were recorded.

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

## Reference implementations

ASoftware documents [72–76 FPS at native size and 92–96 FPS with reduced rendering](https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/engine/runtime/xnuhost/src/config.c#L611-L623)
for Settings inertia on the Galaxy S25 Ultra. Its [display writer](https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/engine/runtime/xnuhost/src/display.c#L214-L220)
can run at 120 Hz. Verify the final presentation rate and motion separately.
The [OneiOS Galaxy S26 configuration](https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/s26.md#L116-L118)
needs a matched-duration comparison. Keep the AHardwareBuffer path for the Android
app and measure the queue, GPU, fence and panel stages separately.

The [ASoftware app documentation](https://github.com/FengQiuFQ/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/README.md#L174-L182)
records catalog browsing and lists sign-in, downloads and purchases as unavailable.
For Next, check DNS, HTTPS, anonymous catalog access, normal download, installation
and first launch as separate steps. Test local IPA import with a developer-provided
build. A local import gives no evidence about a store download.
