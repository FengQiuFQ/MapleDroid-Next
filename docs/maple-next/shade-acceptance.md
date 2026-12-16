# Notification shade and wallpaper acceptance (Huygens)

This is the runbook for this line, not a claim of improved device frame rate.
Keep native resolution, effects, samples, wallpaper and the normal unprivileged app path.
No queue-depth policy, producer drop or removed dependency is enabled by these diagnostics.

## Deliverables and rollback

- `gpu/host/surface_flow.hpp` and `--surface-flow`: default-off numeric declarations.
  Rebuild **GPU Host only** against the package's matching runtime headers/library.
  No guest bundle, wire feature negotiation or Rust library changes are needed.
- `gpu/perf/surface_flow.py HOST.log SAME_RUN.trace`: exact queue/sequence/length joins.
- `gpu/perf/shade_windows.py REVIEWED.json`: full and sustained visible-content windows.
- `tests/host/surfaceflowtest.cpp` and `gpu/perf/test_{surface_flow,shade_windows}.py`:
  bounds, reuse, failure and missing-evidence regression. Build/run on GitHub Actions only.
- Disable by removing `--surface-flow` and restarting Host, restoring the operator's
  previous arguments. Source rollback reverts this PR alone. Never remove surface waits,
  `SURFACE_ORDER`, `COMMIT_ORDER`, releases or the old-image protection for a comparison.

## What the existing evidence establishes

Archived `nxtDetailA0/1/2Close` recordings predate v0.9 and are **not** new-build controls.
Within each run, split elapsed time from first wallpaper GPU start to last finish in half.
Early halves have 187 wallpaper jobs / 162 compositor jobs; late halves have 226 / 130.
Complete consecutive compositor-finish intervals containing at least two wallpaper jobs
are 23/159 early and 85/127 late (cross-boundary intervals excluded).
For the late 77 two-wallpaper intervals, the median interval is 16.031 ms and the median
wallpaper timestamp-envelope union is 12.500 ms; these medians must not be added to other
component medians. Even 164 one-wallpaper intervals have observed GPU envelopes above
8.333 ms. This prioritizes wallpaper cost and actual consumption, not a global queue limit.

These are calibrated GPU timestamp envelopes, **not** effective FPS, utilization, or proof
that a producer may be skipped. Existing records do not identify the actually sampled
surface generation. Scheduled notifications are not `vkQueueSubmit`. Do not combine
different gestures, restarts, clock domains or the two approximately 58 ms task windows
whose final states differ. Missing declarations remain unknown.

## Short dependency capture (not a performance benchmark)

The device window has not been assigned. Huygens will execute under the shared schedule,
or analyze the shared records, after the batch's single package change. Do not install
another APK or reset user data to run this document.

1. Record exact installed APK/build SHA, GPU library SHA, driver, original resolution,
   wallpaper key (no notification text), panel and guest rate, brightness, thermal status,
   memory pressure and whether this is the first gesture after boot.
2. Use the Actions-built package with `--surface-flow` in `files/gpu-host.args`. Preserve
   all unrelated arguments. This option rejects `-v`, `--trace` and `--trace-draws` with
   exit 2 so it never enters the uniforms/content decoder. Restart Host normally.
3. For a short isolated run, also use the existing `--env` argument and
   `REIMS_VGPU_TRACE=<operator-selected-app-private-path>`. Do not change the library or
   shader variant. Capture three pull/close gestures from the same screen, plus Settings
   launch/Home. Use an empty notification state; no notification contents are needed.
4. Keep input DOWN/UP times, numeric Host flow, runtime trace and display data from **one
   process session**. Capture a same-process RAW/MONOTONIC bracket when card timestamps
   are used; ring trace is MONOTONIC. Retain the bracket's uncertainty rather than forcing
   events inside it into an order. Keep full original files privately, not in Git.
5. Remove both diagnostic options, restore the saved arguments and restart. Confirm normal
   rendering, Home/Settings return, reverse gestures and no old images. Diagnostic copying,
   locking and stderr output perturb timing; never use this run to claim a speedup.

Flow format is `flow QUEUE SEQ BYTES MASK [uSERIAL:CPU_GEN:FLAGS] [sQUEUE:SEQ] [cQUEUE:SEQ]`.
`MASK` bit 0 means SURFACE_ORDER; bit 1 means COMMIT_ORDER. `?` means incomplete, malformed,
oversized (>256 KiB), unknown block or changed block-map epoch. At most 32 declarations
are formatted. A leaf lock protects only diagnostic mappings, never host callbacks.
The initial submission-ring look and an overrun may be absent. A mapping stable during
the snapshot still cannot prove resource lifetime before that snapshot; serials are
diagnostic process-local identities, not IOSurface IDs, addresses, names or pixels.

The join accepts one exact cenc record per `(queue, seq)` with matching encoded byte size
(cenc omits the 40-byte command header). Duplicate/restarted, truncated or conflicting
records are rejected. Output is a **candidate declared writer/read intersection** only:
explicit cross-queue SURFACE_ORDER, one shared serial and CPU generation, known write-only
and read-only flags. COMMIT_ORDER alone is never classified as actual GPU consumption.
Aliases, sampling and readiness still need their own evidence before any reorder/drop fix.

## Original-package baseline and candidate acceptance

Before comparing changes, save an unchanged original-package run at the current integration
SHA using exactly the same gesture count and settings. Do not reuse pre-v0.9 records as A.
Use three pull/close pairs per block, with ABBA blocks (12 pull and 12 close gestures per
variant). Keep first-after-boot separate; do not merge cold, warm, 60 Hz and 120 Hz controls.
If temperature changes, stop and re-pair at the same thermal status instead of normalizing it
away. Keep wallpaper, resolution, driver, brightness, refresh settings and capture method fixed.

- **Full window:** actual DOWN through UP+2000 ms, fixed before looking at timings. Include
  first motion, long stalls and an idle endpoint. If the animation is still active at the
  endpoint, label truncation and repeat with a predefined longer window for both variants.
- **Sustained window:** UP+100 through UP+600 ms, only if the same intended animation is
  visibly active throughout both variants. Otherwise mark it ineligible and choose a shared
  predeclared interval on a subsequent run, never keep just the smooth frames.
- Score panel presentation timing separately from reviewed distinct visible content. SF
  timestamps alone do not establish effective FPS. Use privacy-safe motion correlation /
  frame review to assign numeric image identities; reject whole-screen recorder freezes
  contradicted by live presentation data. Do not use exact pixel hashes as motion evidence.
- Report input to first meaningful movement, repeated pictures, large motion steps, effective
  changes/s, P99 and max visible hold, >50 ms holds, per-gesture counts and paired deltas.
  `shade_windows.py` includes clipped window-edge holds in its hold statistics (these are not
  SF inter-present quantiles). Do not claim a 120 Hz idle wallpaper should keep changing.
- Keep first five movement frames, sustained motion, and final settle separate as well as the
  full window. Check text, transparency, wallpaper phase, old-content flashes and missing layers.
  Extend a winning same-state comparison to 10/30 minutes before a thermal stability claim.

## Numeric acceptance input

Store reviewed real-run JSON beside the private recording. Schema (symbols below are
descriptions, **not measured values**):

```text
run: unique same-session gesture key
metadata: {build_sha, apk_sha256, variant, driver, wallpaper_key, resolution,
           actual_panel_hz, actual_guest_hz, thermal_status, brightness, cold_or_warm}
windows_ns: {full: [start, end], sustained: [start, end]}
coverage_ns: [[first observed ns, last verified covered ns], ...]
samples: [[observed presentation ns, reviewed numeric image identity], ...]
```

Times use one calibrated clock. Keep the last observed image at/before each window's start
and verified coverage to its end. Samples are strictly increasing; unchanged images keep
their identity even across new presents. Coverage holes yield `capture_gap` / null rate,
not a long freeze. No initial image yields `missing_initial_image`. Do not bridge a hole
using the previous image. A retained image with continuous coverage counts as a hold.

Run the script on the reviewed file using the Actions regression environment or provide it
to Huygens with the raw shared records. Raw images, notification text, coordinates and
device identifiers are not included in the repository or public artifacts.
