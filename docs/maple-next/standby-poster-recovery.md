# StandBy Clock poster recovery

Ported from tiann/iDroid #2514, commit 6af7851c070330bdbda83b81eda6cd4d0c978d7b
(nitestarzz; original author and sign-offs retained). The upstream author reports a
PosterBoard restart loop when an ambient Clock configuration lacks a descriptor identifier.
That report is not a measurement on the current Next device.

Before iOS boots, fwprep job examines only ClockPosterExtension configurations in
PRBPosterExtensionDataStore. It moves a configuration only when its role is exactly
PRPosterRoleAmbient, its versions directory exists, and its descriptor identifier is
missing or a regular empty file. A nonempty identifier, another provider/role, missing
versions, symlinked path or unreadable/unknown descriptor is left alone. It does not
disable Clock, StandBy, wallpaper rendering or PosterBoard.

## Preserved data and recovery

Each move reserves a new directory under:

    private/var/mobile/Library/iDroidBrokenPosters/UUID[.2, .3, ...]/
        origin.path
        configuration/

origin.path is the original root-relative store path; configuration/ is the complete
original directory, moved by rename, including versions, contents and permissions. An
existing backup is never replaced. Metadata or rename failure leaves the original in
place and reports an error; the scan continues to the next configuration. This check
also runs after independent iOS job/cache errors, because the app can still boot then.
The macOS job path is unchanged.

Recovery is an explicit maintenance operation with the guest stopped, not an automatic
boot action. Preserve the backup first. Verify origin.path names the expected Clock
configuration inside this root and that the original location is absent. Move the
configuration directory back to that exact path without replacing an existing entry.
The regression test performs this round trip and checks binary bytes and permissions.
An unrepaired configuration still has the same defect and will be isolated again on
the next job run; do not invent a descriptor identifier to make it pass the check.
No device data is copied into GitHub tests or artifacts.

## Build, rollback and device acceptance

Rebuild fwprep / libfwprep through GitHub Actions and include it in the coordinated
Next package. GPU Host, guest bundle, Rust library and shaders are unchanged. Revert
this PR's merge independently for source rollback; backups remain in place and are
never automatically removed or restored by a rollback.

At the shared device window, retain the original wallpaper, resolution, effects and
ordinary non-root mode. Before and after the same boot sequence, compare PosterBoard
exit/restart counts over two minutes and its final liveness, the boot-job result,
recognized/moved counts and preserved backup/origin pairs. Verify normal lock-screen
and Home wallpaper, first and repeated notification pull/close, StandBy entry/exit,
respring and a second boot. Keep an unaffected-root control. Do not inject faulty
configuration files into the user's live data to obtain a positive result.

Report removal of an identified restart loop separately from effective frame-rate,
first-motion and P99 measurements. The CPU fixture tests do not establish device FPS.
