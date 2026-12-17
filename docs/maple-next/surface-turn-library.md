# Precompiled IOSurface turn library (Huygens)

Port of tiann/iDroid #2763, signed source commits `16420aaf` and `e5d86299`, merged
upstream as `5abe029600a014548edf22a4905ae1057915a09b`. The inspected upstream tip
`a2bf1545f31c1ef775bb10de412a5b5a846aa7d1` also contains a separate setup UI change;
this port includes only #2763. Everett's authorship and original DCO are preserved.
The nested bundle patch retains its existing GPL-2.0-or-later OR LGPL-3.0-or-later
source license; no generated library, firmware or shader binary is checked in.

## Behavior and compatibility

When Xcode's optional Metal compiler runs, `scripts/build-gpu.sh bundle` extracts the
existing `kRgfxRotateSource`, compiles it for the same iOS minimum, generates a private
header and enables `RGFX_EMBED_TURN`. The bundle tries this library once. A device that
rejects it still uses `newLibraryWithSource`; builds without the optional compiler retain
that original source path even if a previous build left a generated header behind.

Only library creation changes. The turn shader, rotation 0/1/2/3 mapping, sampled physical
plane/aliases, private drawing target, load/store/resolve, cross-queue dependencies and
Next performance patches remain unchanged. The new patch is appended after the current
Next Reims series. GPU source pins and the Metal2Vulkan series do not change.

Upstream's author reported standalone `metalsurf` rotations 1/2/3 failing with no launchd
compiler service on Pixel 10 Pro/Tensor G5, and passing after rebuilding the bundle with
the toolchain. The author also reported metaltri/metalblur/metalfetch passing and only
building watch/Mac bundles. This is **author evidence**, not Next/Adreno device acceptance
or evidence that a fully booted iOS guest has the same failure. No FPS claim is made.

## Cloud regression and components

- `Surface turn library QA`: prepare the complete current patch series; execute the real
  build block with mocked tools for compiler present/missing, stale header, empty source,
  compiler failure and link failure. Compare all non-loader source with the previous
  source so shader pixels, rotation mapping and lifecycle code remain unchanged.
- On a macOS Actions runner, compile and execute the actual Objective-C conditional with
  a mocked device: embedded acceptance, rejection/source fallback, both failures, source-only
  build and one initialization across repeated calls. A before-patch negative control must
  fail specifically at the embedded-load assertion. These are CPU contract tests, not GPU
  or pixel tests.
- Existing GPU patches checks validate both series and the changed commit. Existing APK
  Actions rebuilds the actual iOS/watch/Mac bundles. Availability of the optional Metal
  compiler and device acceptance remain separate evidence; source-only success is not
  recorded as precompiled-library acceptance.

The device candidate needs the **rebuilt guest Metal bundle** and updated packaged assets.
No GPU Host, Rust library, wire ABI, shader translation policy, touch or orientation setting
change is required. Use the release owner's unified candidate; do not install a separate
package or reset data for this line.

## Same-package acceptance and rollback

Huygens owns analysis under the shared device schedule. Keep original resolution, wallpaper,
effects, refresh rate, temperature and the normal non-root path. Record candidate SHA and
bundle hash, and whether the build actually carried a precompiled turn library.

1. In the existing isolated GPU test environment, run `metalsurf` in a standalone guest
   without adding a compiler service. Require zero wrong pixels in rotations 0/1/2/3 for
   shader, alias and surface reads; repeat with a fresh host. Keep failures and exit codes.
2. In a normally booted guest, rotate portrait/landscape both directions, including Home,
   Settings, notification shade, app switching and respring. Check backdrop orientation,
   stretching, stale images, native touch mapping and normal return to portrait. Keep full
   and sustained visible-content windows separate if timing is compared.
3. Run metaltri, metalblur and metalfetch; check normal wallpaper and camera preview.
   Watch/Mac execution needs the corresponding guest/device and is not inferred from builds.

Until these records arrive, device benefit and original-quality acceptance remain pending.
The feature has no runtime risk switch. Roll back this PR independently and rebuild the
bundle/assets to restore source-only creation; retain existing Next rotation/performance
patches and all user data. Generated build output alone must not select a newer feature.
