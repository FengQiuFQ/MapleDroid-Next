# Optional Bilibili playback comparison

This port of maliu0119's [iDroid #2556](https://github.com/tiann/iDroid/pull/2556)
at `d73335926d62` tests a specific symptom. Decoded frames change and Picture
in Picture shows motion, while the inline or full-screen video stays black.
The adapter requests the player's sample-buffer renderer and refreshes its
layer on a deferred foreground check. It uses private player methods. A
player update can change their behavior even if their signatures still match.

## Select one profile

The **Bilibili playback adapter** GitHub Actions workflow builds a separate
`bili-sample-arm64` artifact. The library and profiles are absent from the
regular APK. Use the Next panel containing this change and the library and
profile from the same run. The original installer for builds 686 and 721
uses a different library and startup configuration.

With the phone guest stopped, stage `idroid-bili-next.dylib` in the panel's
private `files/root/usr/libexec/` directory. Place one profile in
`files/bili-video.profile` last, keeping its bytes intact. Leave any
existing experiment files intact until their owner has removed them.

| Profile | Effect on the next normal phone guest boot |
| --- | --- |
| Absent | Original playback path |
| `sample.profile` | Request sample-buffer rendering and leave decoder choice to the player |
| `sample-software.profile` | Also request software decoding for all clips in this player process, if supported |

Use the software profile only to compare a clip with green frames. Monitor
CPU, heat, audio sync and dropped frames. The adapter leaves resolution,
effects and the Android AVC and HEVC options alone. Profile matching checks
the library SHA-256 to catch mixed builds. Only use trusted build outputs.

## Conflicts and rollback

The panel never edits `ikernel.args` or `ikernel.run`. Decoder-only flags
can coexist. Other custom arguments, a custom program, an existing loader
override, the original adapter or its staging directory suppress this
comparison. Safe boot skips it too. An existing independent loader remains
under its owner's control.

Before passing the two settings to a guest process, the kernel checks for
the app executable and its exact `application-identifier`. It accepts
`746845GC96.tv.danmaku.bilianime` (the [published association](https://app-site-association.cdn-apple.com/a/v1/b23.tv))
and `IDROIDAPPS.tv.danmaku.bilianime` (Next's local IPA signer). A different
signing prefix, a missing entitlement or an extension skips the comparison.
This scopes the compatibility setting by declared identity. It does not
authenticate the publisher of a locally signed IPA.

To roll back, stop the guest, remove only the comparison profile and start
the guest again. The optional library can remain inert or be removed while
stopped. Changing the profile leaves the currently running process alone.

## Device acceptance

Keep the same app build, clip, stream quality and decoder flags. Compare
off, sample and off again. Record decoded frame changes separately from
visible motion inline, in full screen and after a Picture in Picture round
trip. Check pause, seek, audio sync and the first second after returning.
Layer recreation may briefly flash black. Verify camera preview, recording
and Photos playback separately. The upstream author's V2505A results cover
the original adapter on 686 and 721. Next still needs its own device run.
