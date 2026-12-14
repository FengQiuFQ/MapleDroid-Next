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

The integration build replayed 46 metal2vulkan and 25 reims-vgpu patches. The
Android arm64 kernel, display library and Vulkan runtime built with NDK r29 and
16 KiB load alignment. On the vivo V2505A, `regiontest` passed and `memobjtest`
passed all 64 assertions. Android resource linking, Java compilation and the four
Java tests below passed. A full Next firmware boot and 30-minute endurance run
remain open.

## Device measurements

The measurements below use private instrumented FrameLab builds. They establish
component baselines. Repeat on a complete Next build before publishing release
performance. Device configuration was Adreno 840, Android 17, 1440 × 3168 panel,
1170 × 2532 guest, with a 120 Hz guest request. The panel also reported 60 Hz
during some idle periods. Keep firmware, credentials, video and raw traces local.

| Scenario | Observations | Limits |
| --- | --- | --- |
| Mercury wallpaper | In three pull-downs per build, median GPU time for the six-draw full-size command fell from 15.6 ms in v9 to 1.5 ms in v14 each time. Closing medians were 15.2/15.2/15.2 and 1.5/1.5/1.8 ms. | v14 added #1613. This covers wallpaper work only. The first pull still stalled and one panel capture had a gap. |
| Rapid reversals | In v15, baseline vs a short commit bridge gave 10/11 vs 0/22 merged presentations, 10/11 vs 4/22 jumps and 33.22 vs 25.43 ms median last-old to first-new motion. | New DOWN to movement remained 68.50 vs 68.74 ms. One baseline recording included a 60 Hz poll and was excluded from the fixed-rate comparison. |
| Settings launch | A real cold-start recording showed a list at about 1.15 s and settled near 1.62 s after release. An Ethernet row appeared after the initial list. | A highlight, placeholder or early animation can precede usable content. Cold and warm results need separate samples. |
| Memory precreation | One v16 trial per condition gave 147.56 vs 164.76 ms to the first new card presentation and 197.42 vs 206.30 ms to sustained presentation (enabled vs disabled). | Thermal levels differed. Neither card tap had a slow open before its first swap. A subsequent disabled run returned home instead of opening the switcher and is excluded. |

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
  tests/android/{ScrollPacingTest,InstallHistoryTest}.java \
  tests/host/{InstallJobsTest,IpaSpaceTest}.java
for test in ScrollPacingTest InstallHistoryTest InstallJobsTest IpaSpaceTest; do
  java -cp "build/next-tests:$cp" "dev.idroid.panel.$test" || exit 1
done
```

## Reference implementations

ASoftware documents [72–76 FPS at native size and 92–96 FPS with reduced rendering](https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/engine/runtime/xnuhost/src/config.c#L611-L623)
for Settings inertia on the Galaxy S25 Ultra. Its [display writer](https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/engine/runtime/xnuhost/src/display.c#L214-L220)
can run at 120 Hz. Verify the final presentation rate and motion separately.
The [OneiOS Galaxy S26 report](https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/s26.md#L116-L118)
needs a matched-duration comparison. Keep the AHardwareBuffer path for the Android
app and measure the queue, GPU, fence and panel stages separately.

The [ASoftware app documentation](https://github.com/FengQiuFQ/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/README.md#L174-L182)
records catalog browsing and lists sign-in, downloads and purchases as unavailable.
For Next, check DNS, HTTPS, anonymous catalog access, normal download, installation
and first launch as separate steps. Test local IPA import with a developer-provided
build. A local import gives no evidence about a store download.
