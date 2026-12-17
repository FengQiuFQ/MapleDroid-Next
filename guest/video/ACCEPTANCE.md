# Single-install video acceptance

Run during the assigned test window on the batch owner's installed Next
candidate. Use a designated synthetic motion clip with a sync cue. Keep
the same phone guest, player build, stream quality, AVC/HEVC settings,
orientation, display size and refresh policy across runs. Record thermal
state and actual refresh. Do not change resolution, effects or decoder flags.

## Phone preflight and short run

Use a normal iPhone guest boot for each mode. Reattaching the panel or
reopening the player alone does not reread the profile. Decoder-only
`--avc-decoder` and `--hevc-decoder` options can stay as they are. Safe
boot, other custom kernel arguments, an `ikernel.run` file or a competing
loader suppress the comparison. Upstream tiann/iDroid#2281 covers AVC in
macOS WebKit. The iPhone decoder bridge runs in `videocodecd` separately
from the optional renderer in `bili-universal`.

For the three-mode comparison, use A → B → C → A2 with one verified
library. C replaces only the B profile with `sample-software.profile`
while stopped. It is an explicit decoder comparison. Skip C in routine
A/B runs. For each boot play the same test pattern inline, full screen,
then inline again for 10 s each. Repeat once through PiP. Always finish
by restoring A2, including after a failed comparison.

The renderer requires a matching phone application image and the player
classes and method signatures listed in `bili-sample.c`. If the renderer
check fails, both overrides stay off. A missing or incompatible decoder
getter can still leave the renderer selected in C. Record any unobserved
backend as unknown.

For a candidate containing upstream #2340, default mode A also permits
EAGL to discover Apple's Metal renderer through the accelerator's
`IOGLESBundleName`, `IOGLESMetalBundleName` and boolean
`IOGLESDefaultUseMetal`. This does not select Bilibili's player backend.
Record renderer discovery, context creation and video-layer submission
separately from decoding and visible motion. A published property alone
is not a passing video result. Preserve A before trying optional B or C.

## Native attachment compatibility

A candidate containing tiann/iDroid#1658 also translates a separate
Depth32Float and Stencil8 pair into one Vulkan-compatible attachment.
It preserves the original client textures, deferred stores and resolves,
partial render area, memoryless usage and fixed-point depth behavior.
This is not a player-backend selector or a decoder change. Whether the
phone's Bilibili path uses such a pair is unobserved.

An eligible separate pair whose required combined allocation or Load
transfer fails now returns no encoder. Intentional bypasses stay unchanged.
Failed post-pass Store or Resolve transfers identify their plane and action
through the bundle's existing log. Both encoder completion paths also mark
the command buffer so its completion reports an Internal error to the caller.
These error-path checks and the 4x
stencil output assertion do not establish pixel or playback correctness.

The cloud routing checks exercise the actual bundle wrappers and
serialized commands, including ordinary/parallel transfers and existing
GL and IOSurface cases. Their texture/device fixtures are not a Vulkan
rendering result, decoded frame, displayed layer or device playback pass.
The compiler may additionally validate the helper shaders when the runner
has a Metal device; its absence must not be described as a shader run.

Include the native A sequence and camera/Photos checks below in the
single-install window. For native-only acceptance start at step 3 below
and follow the "Checks per run" matrix; no adapter artifact is needed.
Record separate-pair pipeline/pass refusal counts
only if existing content-free diagnostics expose them. Mark unavailable
counts unknown. Keep the optional B/C profiles off for the native check.
The port is an independent GPU-bundle change and can be reverted without
removing renderer discovery, native decoding or the optional adapter.

## Pair the files

1. **For optional B or C only**, use the APK run's full commit and the corresponding **Bilibili playback
   adapter** run. For automatic runs the summary names the APK run ID.
   Compare the downloaded ZIP's SHA-256 to its Actions artifact digest.
   Check the full commit in `SOURCE_SHA` and the four entries in
   `SHA256SUMS`. Confirm that the selected profile names the intended
   mode and contains the library's exact SHA-256. Preserve line endings.
2. Check that the phone guest is stopped before changing files. Use the
   existing package's private files area. Leave custom boot files, older
   experiments and other users' files alone. If a conflicting setting or
   stale library exists, record the conflict and keep the original state.
3. **A, default**. Check that `files/bili-video.profile` is absent.
   Boot normally. Complete the matrix below. Stop the guest.
4. **B, sample**. Stage the verified library only at
   `files/idroid-bili-next.dylib`. Verify its digest there.
   Copy `sample.profile` last, via a temporary file in `files/`, then
   rename it to `bili-video.profile` and verify its digest. Boot normally.
   Run the same matrix. This requests the player's sample-buffer renderer
   and keeps the player's decoder policy.
5. **A2, recovery**. Stop the guest and remove the profile created in B
   after checking its digest. Remove the staged library if still owned by
   this run. Check the paths and restart the guest normally. Repeat the
   matrix. Use the same recovery after interruption. A stale temporary
   file alone does not activate the adapter. Keep the installed APK and data.
6. Only for a separate green-frame investigation, repeat B with
   `sample-software.profile` and follow it with A2. This setting can
   affect every playback in the target process. Mark actual decoder
   selection unknown if the backend was not observed.

## Checks per run

| Step | Observation |
| --- | --- |
| Inline | Observe moving test pattern for 10 s. Check motion independently of controls, clock and audio. |
| Full screen | Enter and observe for 10 s. Check aspect, color and sustained motion. |
| Inline return | Exit full screen. Time to moving picture. Observe the first second and another 10 s for a later freeze. |
| PiP and return | Check motion in PiP and after restoring the player. Repeat with a second transition within 950 ms. Check that only the latest request refreshes the view. Return from the background just after the first check and again after the retry window. Record any late flash or missed refresh. |
| Playback | Pause, resume, seek in the test clip. Check motion, sync cue and stability after each change. |
| Camera and Photos | Use a test card in a controlled scene. Check preview, short test recording and playback of that test asset only. Do not export media or open personal items. |

A pass requires correct visible motion, color, controls and return behavior.
The optional adapter checks after 950 ms. While inactive or detached it
allows four more checks at 250 ms intervals on the main queue. A suspended
guest can deliver callbacks later. Record actual return time separately.
Record a transient black flash separately even if playback recovers. Any
missing evidence stays unknown. Separate requested mode, mapped library,
observed renderer, actual decoder, video layer and visible motion. A mode
file or loaded library alone cannot establish the player's choice. A
decoder completion, clock tick or panel refresh alone cannot establish a
visible picture. Use only existing content-free counters or an observer
of the designated test clip. For unobserved stages record `unknown`.

## Private result sheet

Keep the filled copy under the video's ignored `build/guest-video/acceptance/`
directory. Only anonymous counts, states and timings belong here. Never
collect titles, URLs, account data, history, screenshots, recordings,
audio, raw logs, media bytes or fingerprints of viewed content.

```text
apk_commit,apk_run,adapter_run,archive_sha256,library_sha256,profile_sha256,mode,player_build,quality,refresh_hz,thermal
run,step,profile_verified,library_mapped,renderer,decoder,decode_count,layer_count,motion,first_motion_ms,black_count,green_count,freeze_count,av_sync,result
```

Use one row for each step. Mark each result pass, fail, blocked or
unobserved. Keep camera checks separate from playback. Compare A, B and
A2 only when the clip, quality and operating conditions match.
