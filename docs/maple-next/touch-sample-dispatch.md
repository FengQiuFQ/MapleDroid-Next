# Touch sample dispatch

Port of tiann/iDroid #2605, source `ec9784327a6f3e9875cfb3d6130b78097dc97298`
by WindySha, merged upstream as `99a5b4e0`. The inspected upstream tip is
`c7c80b96aa75d6de24703db22c46bbaa00acdd07`. Original authorship, co-author and
DCO are retained. This is independent of the turn-library port and live-refresh targets.

PanelView requests Android unbuffered dispatch at the original ACTION_DOWN, before
mouse routing and pose transforms. Historical and current samples still travel with
their own original timestamps, positions and pressure. Existing Next drag/slop,
120 Hz match, lift ticket and rapid re-press handling are unchanged. No guest,
JNI, GPU Host or Rust change is needed; rebuild the Android Java/APK assets.

Actions compiles and executes the real event-entry prefix and MOVE dispatch loop
with synthetic events. Batched and split samples must match for finger/stylus and
pre/post API 34 clocks; removing the dispatch request must fail the entry assertion.
The existing rotation/pinch/edge reversal and ScrollPacing controls also run in
Actions. A full Android source compile checks the real API call. These CPU tests
do not model Android dispatch timing or prove a frame-rate gain.

Upstream reports lower sample age and fewer missed refreshes on a 60 Hz Pixel 9;
that is author evidence, not Next/120 Hz acceptance. The main thread can now wake
per sample while touching; measure its CPU cost and thermal tail as well.

Under the shared device schedule, compare a named base and unified candidate at
native quality with identical wallpaper, panel/guest rates and thermal state.
Use the existing exact/glide/change gestures in ABBA order; record actual DOWN/UP,
first movement, reversal median/P90, lift jumps, unique frames and full/sustained
intervals. Check multi-touch, cancel/new DOWN, iPad pinch and pen, rotated touch,
macOS pointer and disconnect. Keep Android callback counts distinct from samples
forwarded to iOS. No device benefit is claimed until those records are available.

Rollback this focused PR and rebuild the APK to restore buffered Android delivery;
preserve existing Next pacing, user data and the working non-root path.
