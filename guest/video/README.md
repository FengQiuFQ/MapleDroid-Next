# Optional Bilibili playback comparison

This port of maliu0119's [iDroid #2556](https://github.com/tiann/iDroid/pull/2556)
at `d73335926d62` tests a specific symptom. Decoded frames change and Picture
in Picture shows motion, while the inline or full-screen video stays black.
The adapter requests the player's sample-buffer renderer and refreshes its
layer on a deferred foreground check. It uses private player methods. A
player update can change their behavior even if their signatures still match.

## Select one profile

The **Bilibili playback adapter** GitHub Actions workflow produces a separate
`bili-sample-arm64-<commit>` artifact. A manual **APK** run on
`Maple-iDroid-Next` requests it for that APK's exact source commit. Check
`SOURCE_SHA` against the APK run's full head SHA and verify the archive
digest and `SHA256SUMS` before staging. PR builds use a test merge commit.
The regular APK omits both the library and profiles. The original installer
for builds 686 and 721 uses a different library and startup configuration.

With the phone guest stopped, stage `idroid-bili-next.dylib` in the panel's
private `files/` directory outside the guest root. Place one profile in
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
under its owner's control. The panel passes the selected mode and digest
privately to the kernel. It consumes no guest environment slots and leaves
the developer's trace filter unchanged.

The kernel checks a fresh copy against the selected SHA-256 on each
eligible launch. The player sees a sealed memory file under the library's
install name for the lifetime of that image. Editing or replacing the
staging file cannot change those bytes. A missing file, symlink, hash
mismatch, insufficient file size limit or unavailable seal leaves the
original player settings intact. The install-name redirect ends on exec.
An already opened descriptor can still refer to the read-only copy of
the public adapter. It gives no access to the host staging file.

After mapping the executable, the kernel requires its host device, inode
and selected slice to match the held image used to read the declared
top-level `application-identifier`. It checks file size and change time before
and after reading the signature, and compares the entitlement bytes against
the digest captured before mapping. A detected change, duplicate
settings or a competing loader suppresses the override. It accepts
`746845GC96.tv.danmaku.bilianime` (the [published association](https://app-site-association.cdn-apple.com/a/v1/b23.tv))
and `IDROIDAPPS.tv.danmaku.bilianime` (Next's local IPA signer). A different
signing prefix, a missing entitlement or an extension skips the comparison.
This scopes the compatibility setting by declared identity. It does not
authenticate the publisher of a locally signed IPA.

To roll back, stop the guest, remove only the comparison profile and start
the guest again. The optional library can remain inert or be removed while
stopped. Changing the profile leaves the currently running process alone.

## Device acceptance

Use the [single-install acceptance sheet](ACCEPTANCE.md). The upstream
author's V2505A results cover the original adapter on 686 and 721.
Next still needs its own device run.
