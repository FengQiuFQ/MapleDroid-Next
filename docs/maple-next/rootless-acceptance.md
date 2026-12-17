# Optional guest rootless acceptance

This integration is for an iPhone guest. It does not obtain Android root.
Both persisted Settings choices default to off. No bootstrap or package archive
is bundled in the APK; the user explicitly downloads SHA-256/size-pinned inputs.

## Delivery chain

- `SettingsActivity` confirms the Sileo download before setting
  `sileo_enabled_<model>`. `tweaks_enabled_<model>` is a separate opt-in.
- `fwprep sileo list/tar` owns input provenance and converts verified downloaded
  Procursus/Sileo payloads. `SileoDownload` writes readiness only after validation.
- `GuestFiles` installs `idroid-pkgclient` from APK assets; `SileoBootstrap`
  extracts under guest `private/var/jb`, retains an interrupted-install marker,
  refreshes managed helpers, and preserves repositories/unmanaged applications.
- `fwprep job -packages` updates the actual launchd binary cache. Turning the
  feature off or using safe boot removes package jobs and daemon filters first.
  If strict disabled cleanup fails, Kernel stops before starting the guest.
- `Kernel` supplies `--sileo` only for the installed opt-in phone runtime, and
  `--tweaks` only for the additional opt-in. `proc::exec_image` expands scripts,
  chooses the injector once, and publishes the mapped image and injection state.
  `fork` inherits this state and a new exec resets it. Crash thresholds and safe
  mode suppress further managed loading while retaining package files.

## Cloud evidence

The PR's Rootless opt-in QA executes the actual proc/fork/image/STATUS path,
interpreter inode and argument checks, and exact compiling negative controls.
The disabled-boot suite invokes production Java and a real complete fwprep CLI
on synthetic caches, including rejected writes/retry. Standard Actions build
Java/resources, the native kernel, the signed installer helper and guest tests.
The earlier exec snapshot and Apple-services job lifecycle controls stay active.
These checks do not prove a tweak has loaded in the real guest dyld.

## Unified device window, not yet executed

Use one final official Next source SHA and its complete matched components.
Do not use a PR build as the daily package. Do not enable plugins on the user's
behalf. With a consenting test root and no personal repositories or plugins:

1. Ordinary boot: both preferences false; no `--sileo`/`--tweaks`, no package
   daemon jobs and no managed injector. Check the protected Store/Music paths.
2. Explicit Sileo-only opt-in: exercise cancel, download failure, retry, and
   the first following boot. Verify `/var/jb/bin/sh`, dpkg, apt, Sileo, actual
   package-helper deployment/signature and the managed app registration.
3. Install one specified harmless test package; record dpkg/apt exit status and
   the application/daemon result. Confirm no independent IPA or repository data
   changed. A Settings switch alone is not a package-manager acceptance.
4. Only after explicit plugin consent, use a specified test plugin and verify
   actual dyld-loaded image plus its observable test effect in SpringBoard and a
   test app. Exercise a daemon filter separately. Do not infer loading from envp.
5. Disable plugins and restart, then disable Sileo and restart. Check cached
   package jobs/filter removal and absence of managed loaded libraries. Package
   files remain. A failed preflight must show a retryable boot failure.
6. On the test root, exercise safe mode and the crash recovery notice. Restore
   both choices to off, remove only this test's profile/package as requested,
   then repeat the ordinary boot checks. Record observed vs unknown separately.

No device, package installation, personal data access, Android root request or
manual APK dispatch was performed while developing this integration.

## Review boundary follow-ups

Package activation has a distinct `fwprep sileo enable ROOT` preflight after
system/Apple-services migration and extraction. It requires both the real
package cache and current daemon filters; failure keeps this opt-in boot
retryable before ikernel starts. Ordinary disabled roots keep their existing
independent migration behavior.

The container-app spawn exception authorizes an executable rootless script
and its declared executable interpreter, preserving the caller credentials.
Its admission path includes the child's CHDIR actions; ordinary fork is still
denied. Managed injection is selected from the resolved final image, not a
relative spelling. These contracts require Actions and the later explicit
plugin window; source implementation is not a real loaded-plugin claim.
