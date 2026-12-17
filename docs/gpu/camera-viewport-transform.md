# Camera viewport transform selector

The fresh native b97 preview capture reported five `cameracaptured` exceptions in
25 seconds, each naming `-[RgfxRenderCommandEncoder setViewportTransformEnabled:]`.
The same window added no packed-format-546 pipeline refusal. Historical 616, 21,
91 and b97 bundles all lacked this selector; this establishes an existing interface
gap exposed by the active path, not a recently removed method.

The default native video path remains selected. Disabling the GPU only for the
camera service removed that exception in a 36-second control but left the preview
black. Fixing this interface therefore does not establish restored camera output,
Bilibili playback, provider delivery or correct CPU fallback. The independent
provider `outputsChanged` and pixel-transfer diagnostics remain separate changes.

## Implemented contract

- Port Lancy's tiann/iDroid#2840, source `80d3073e06673199a72c81adf46e987ec5813162`.
  `YES` records the existing `0x1031` operation and leaves the viewport and scissor
  intact. Repeated `YES` retains the established viewport. The host already accepts
  this normal transform.
- Disabled coordinates remain unsupported on the pinned Vulkan host. Its typed
  `REFUSED` result by itself continues subsequent operations. Instead of silently
  using the default transform, Next marks this command buffer and fails it before
  submission, surface-access publication, scheduled signals or held-create flushes.
  A later `YES` does not validate earlier encodes in the same failed buffer.
- The failed buffer publishes its real error before scheduled handlers, releases
  its queue slot and retained resources, wakes waiters, and does not signal events,
  present an unrendered image or copy back unrun surface/shadow writes. The next
  valid buffer on the same queue remains usable.
- One diagnostic per process records `enabled=YES`; the unsupported-selector
  diagnostic records `enabled=NO`. Neither contains media, surface pixels or user
  content. This provides the actual argument for the next shared device capture.

No scaler acceptance gate, #2386 shared-event freeze protection, family capability,
video format, viewport coordinate formula, resolution or image quality is changed.
In particular, this does not implement the private disabled-coordinate convention.

## Actions and device verification

`Camera viewport selector QA` builds the actual arm64e driver bundle, executes its
Objective-C wrappers and serializer, and covers ordinary/parallel encoders, disabled
state before/after draws, sticky errors, unmet waits, event values, failed presents,
completion handlers and queue-slot reuse. Negative controls remove the selector,
restore the upstream log-only disabled case and delay the local failure error.
The runtime test reads every pixel of normal 4x4 and inset 2x2 viewports, checks
repeated enabled operations, and records the existing host refusal for `false`.
These are source/wire/pixel checks, not actual camera or Bilibili acceptance.

Use the next unified APK and its exact component manifest. Keep native A selected
(no video profile or adapter loaded), ordinary GPU boot and current app data. For
preview, point the camera at a blank test target for 25 seconds without taking a
photo or recording; exit and reopen once. Collect only new exception reasons,
service restart counts, selector argument diagnostics and anonymous frame counters.
Check for actual changing preview frames and normal UI independently. Recheck
native Bilibili inline, fullscreen and return using the shared synthetic clip.
A missing-selector exception, `enabled=NO` command-buffer error, no provider frames,
transfer failure and accepted-but-black layer are distinct failure classes.

Rollback this change by reverting its focused integration commits and rebuilding
the matching bundle in the next unified package. It changes no guest data or saved
profile and needs no new optional configuration. Keep the last installed APK.

## Next pixel-transfer selector: alpha-test reference

The same-b97-host, Actions `670a83f0` bundle experiment progressed past the missing
viewport selector but then raised `setAlphaTestReferenceValue:` eight times. The
preview remained black while the native UI stayed visible. This is evidence of
the next fatal interface, not evidence that the complete preview is repaired.

Forward the real Objective-C `float` to the existing serializer. Op `0x102b` is
already understood by the b97 host: eight payload bytes, the reference's raw f32
bits and zero padding. No new host binary, wire revision, format or family is
required. Setting this reference does not enable alpha testing or change its
pipeline comparison. The host default and pixel semantics are checked separately
from the Objective-C entry point; no fixed-zero or logging-only implementation is
used. A one-time per-process diagnostic records the actual reference and bits,
without image content. AArch64 passes this argument in `s0` (low 32 bits of `v0`),
not `x2`.

The real Objective-C regression calls the selector without a presence guard, for
ordinary and parallel-child render encoders, and checks positive/negative zero,
nonzero values and a quiet-NaN payload bit-for-bit on the ring, interleaved with
draws. Actions must reject both removing the selector and replacing its argument
with zero. The existing viewport YES/NO completion, no-present and pixel tests
remain in the same job. Actual camera preview and Bilibili playback are still
separate device acceptance items.

Franklin's paired host tests pin the decoder's eight raw reference values and all
0–7-byte truncations, plus a normal pipeline's sixteen texels at the untouched
reference and 0/0.25/0.75/1, before and after pipeline binds. The existing private
alpha-test GREATER pixel test separately exercises enabled comparisons and each
encoder's default reference. Runtime reference starts at 1; a normal pipeline
leaves testing disabled, independent of this setter. No claim is made that this
bundle entry point enables otherwise-unmapped private pipeline descriptor fields.
