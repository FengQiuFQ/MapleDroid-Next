# Feature evidence for Maple-iDroid-Next

Our first target is a stock Android app on the vivo V2505A (SM8850, Adreno 840).
Keep native rendering resolution and Android thermal management. Start each
comparison on the same guest image. See [device measurements](README.md) for
build identities, workloads and the limits of the current results.

The [Root Enhanced Mode plan](root-enhanced-mode.md) keeps a single APK and
ordinary access by default. Record the caller (app, shell or enhanced) and
test each opt-in capability and its rollback independently. No enhanced
provider has passed device acceptance yet.

## Which implementation runs where

| Project and input | Runtime and handoff | What this comparison can establish |
| --- | --- | --- |
| [ASoftware Android][android], iOS 27.0.1 | [HostedService][service] prepares the image, data and overlay. [HostedRun][run] launches `libxnuhost.so`. The C engine runs hosted XNU with native arm64 app processes. | The Android app uses overlay and user-mode networking without root. Takeover stops the Android framework and has different hardware access. Keep separate device results. |
| [asoft-hosted][history] | Derived from OneiOS C revision `c2d281a`. Maintainers report hand-porting fixes through `6d824401`. [Kernel inputs][pins] include XNU 12377.121.6, Droid-VM/UniXNU, UniXNU-droidvm and xnu-linux-toolchain. The original UniXNU repo is a reference. | The [Android manifest][manifest] names local engine `574f7223` on the [0.1.82-s25 line][history-s25]. In v0.1.9.3 the extracted engine SHA-256 starts `24372a1f5dea3794`, matching that manifest. Public engine sources at `1fdda34` explain design. Exact build correspondence remains open. |
| [ASoftware iOS 27 graphics][metal] | Guest NativeAdrenoMetal uses [NativeMetal][native], metal2vulkan `624bab3` and a Turnip build from Droid-VM/mesa. NativeAdreno and AdrenoPM4 belong to the [kernel build][gpu-kernel]. The host handles virtio GPU requests through drm2kgsl. | Compare pipeline creation, residency and synchronization at their actual execution sites. The [GPU add-on][addon] also supplies Store browsing. Record its presence separately from the engine hash. |
| [Android iOS 26 and watchOS][qemu] | `libqemu26.so` uses the `asoft-android` qemu-sptm branch with [reims][reims] and metal2vulkan. | This path shares concepts with Next. Verify the guest protocol and library pins before comparing costs. |
| [Android iOS 16 and Windows setup][qemu] | `asoft-android-ios16` uses `libqemu.so` and a GLES framebuffer upload. ios-sweet is part of the historical kernel lineage. Android reuses setup tools from asoft-ios for Windows. | Compare setup, recovery and data preservation separately from iOS 27 rendering. |
| [OneiOS][one] at `c801314e` | Rust hosted runtime. The [OneOS application][oneos] provides session management. Its [session selection][session] distinguishes hosted and takeover. The [S24 Ultra reference][hosted] uses root even with SurfaceFlinger. | Record the model and session mode. The [iDroid handoff notes][handoff] also study iDroid. Check provenance before crediting a new optimization. |
| [Next][arch] | Native Android app with `ikernel`, [pinned GPU inputs](../../gpu/sources.lock), reims-vgpu and metal2vulkan. The Android [panel](../../app/jni/display.c) hands hardware buffers to SurfaceFlinger. | Keep the direct buffer path. Measure copy costs and completion fences independently in comparisons with OneiOS [snapshots][direct]. |

## Performance and application delivery

Each observation in the last column is local to the vivo unless marked pending.
A module test exercises only the named component. The reference projects have
not been booted on this handset in this round. P0 covers motion and app use,
P1 covers interoperability, P2 covers device-specific work.

| Priority and feature | Reference and conditions | Next path and gap | V2505A observation and next check |
| --- | --- | --- | --- |
| P0 · Input during panel stalls | [SurfaceHolder](https://developer.android.com/reference/android/view/SurfaceHolder) controls hardware canvas access. | [PanelView](../../app/src/dev/idroid/panel/PanelView.java) serializes bitmap changes and posts independently of touch mapping. | A stalled holder no longer blocks an independent input thread in the host test. Check actual main-thread stalls, rotation and fallback frames on device. |
| P0 · Touch sample dispatch | [Upstream #2605](https://github.com/tiann/iDroid/pull/2605), ec978432; author reports a 60 Hz Pixel 9 comparison. | Request unbuffered dispatch on the original DOWN; retain history, timestamps, pen and Next 120 Hz drag/lift/re-press pacing. | [CPU contracts and same-package checks](touch-sample-dispatch.md); Next touch latency, effective FPS and per-sample main-thread cost remain pending. |
| P0 · High refresh | The [S25 Ultra inertia test][speed] reported 72–76 FPS at native size and 92–96 at 2/3 width and height on 2026-11-17. Release correspondence is open. [OneiOS S26][s26] configures 120 Hz. [S26 Ultra][s26u] has a 60 Hz guest on a 120 Hz panel. | [RefreshMode](../../app/src/dev/idroid/panel/Gpu.java) offers Auto, 120, 60 and 30 Hz. Confirm actual modes during motion. | On the same 120 Hz panel, [large steps](README.md#settings-scroll) fell from 119/600 with Auto (144) to 1/600 at 120. Retest onset, reversals and the half-rate tail. |
| P0 · Live display work targets | [Upstream #2612](https://github.com/tiann/iDroid/pull/2612), 33678414/b7a75155; author reports a POCO/MediaTek 120→60→120 comparison. | Forward the effective physical display period to app/Host ADPF; filter idle LTPO dips, reset selection on display switches and avoid refresh-only rotation layout. Guest rate and Next pacing stay unchanged. | [CPU contracts and same-package checks](live-refresh-targets.md). Next caps/recovery, external display and effective-frame/latency acceptance remain pending. |
| P0 · IOSurface writer backlog | [Compositor and bulk lanes][lanes] can share a surface across contexts. | The regular app's [GPU host](../../gpu/host/surface_writes.hpp) waits for the highest reported sequence per queue. Reports require a held block and an acknowledged queue; snapshots, downloads and completion wakes use a fresh Host registration. The bundle still supplies the write set; per-command publication and wire-retirement identity remain open in draft #105. | [Offline replay](../../tests/host/surfacewritestest.cpp) of eight individually delivered writes on one queue needs one completion wake instead of eight. [Queue lifecycle checks](../../tests/host/queueownerstest.cpp) cover rejected creation, replacement and old snapshots. Measure writer depth, wait time, stale tiles and shade frame gaps on device; this does not claim a frame-rate gain. |
| P1 · GPU driver compatibility | [Vulkan adapter #1550](https://github.com/tiann/iDroid/pull/1550), [GPU check #2416](https://github.com/tiann/iDroid/pull/2416), [CPU fallback #2442](https://github.com/tiann/iDroid/pull/2442) | Keep driver selection and the Vulkan 1.1/1.2 adapter automatic. Try app-capable GPU paths first. Require opt-in for CPU fallback, revocable in Graphics. | [Driver tests](../../tests/android/GpuDriverTest.java) cover attempt order with and without opt-in. Verify Mali and Adreno at native resolution, then test cancellation and recovery on a device without a working GPU host. |
| P1 · Display rotation | [Upstream #1360](https://github.com/tiann/iDroid/pull/1360), f2adafd; [#2216](https://github.com/tiann/iDroid/pull/2216), 530954cc; [#2763](https://github.com/tiann/iDroid/pull/2763), 16420aaf/e5d86299 via [Next #213](https://github.com/FengQiuFQ/MapleDroid-Next/pull/213). | Landscape startup, rotation and replay after respring. Repeated layout and first touch retain the display turn while gravity stays flat. An optional Metal toolchain precompiles the unchanged turn shader; unavailable or rejected libraries retain source fallback. | Cloud build/load contracts pass; actual iOS/watch artifacts contain the library. Device acceptance and FPS remain pending. Verify standalone four-direction shader/alias/surface reads, normal boot rotations, face up/down, finger and pen alignment and the 120 Hz handoff; [acceptance and rollback](surface-turn-library.md). |
| P1 · iPad pinch and pan | [Upstream #2347](https://github.com/tiann/iDroid/pull/2347), b7457589. | Settings and the panel button share the pinch destination. At a pan limit the anchor follows the clamped panel. | Pending in ordinary mode. Reverse from each edge, return to 1×, restart and check pinch in iPadOS. Test pressure with a pen. |
| P1 · macOS pointer on an external display | [Upstream #2241](https://github.com/tiann/iDroid/pull/2241), 3fc09a8d. | Absolute mouse events use the source view when the panel rectangle belongs to another display. | Pending in ordinary mode with a mouse and second display. Check both origins, corners, scroll and reconnect. |
| P0 · IOSurface RAM | [Metal](https://developer.apple.com/documentation/metal/mtldevice/maketexture%28descriptor%3Aiosurface%3Aplane%3A%29) uses the surface plane as texture storage. | [Shared RAM](../../kernel/surface_ram.h) keeps ranges in address order through GPU retirement. [Slot hints](../../kernel/surface_slots.h) recheck the ID and lifetime before reuse. | [Host replay](../../tests/host/surfaceramtest.cpp) measures placement and release with `--bench`, free-slot and ID lookup with `--bench-slots`. Check live occupancy, app switching and pixel reuse on device. |
| P0 · GPU and animated wallpaper | [ASoftware][lane] separates compositor and bulk work. Next already separates [contexts, blocks and presents][lanes]. | Next patches 0049 and 0050 follow v0.8’s render-area and deferred-begin changes. Keep the read barrier. Profile repeated pipeline requests separately from GPU execution. | On Next `0ac1f3a8` the full-size Mercury draw group took 7.0 ms median on each of three pulls. [Long gaps](README.md#notification-shade) also contain time with no recorded GPU work. Check Safari blending. |
| P0 · First response | Next emulates workloops on host pthreads. Compare non-root sessions at native resolution. | [Interleaving test](../../tests/host/keventservicetest.cpp) covers serving a queue across an unlocked Mach lookup and skipping busy ports during worker admission. | Host checks only. Correlate release, event delivery, first submit and sustained GPU activity on a warm Settings launch. |
| P0 · Launch, memory and scheduling | [ASoftware session][service] prepares data before boot. Match pressure and thermal state. | The [entry cursor](../../kernel/entry_slots.h), [input reader](../../kernel/panel_reader.h), per-request GPU wakes and capped frame hint selection have host checks. Compare [CPU intervals](README.md#cpu-scheduling-during-a-display-gap) with submissions and GPU work on device. | The Settings list became clear in 410–448 ms on `4b2f6114` using command-end timing. [Merged-build comparison](README.md#merged-build-comparison) still shows long gaps. Measure release to input readiness. |
| P0 · StandBy Clock recovery | [Upstream #2514](https://github.com/tiann/iDroid/pull/2514), 6af7851c; the author reports stopping a PosterBoard crash loop on RedMagic 9 Pro. | Only identified ambient Clock configurations missing a descriptor are moved into exclusive backups with their original paths. Normal wallpaper and all configuration bytes remain intact. | [Recovery checks](standby-poster-recovery.md): fixtures, concurrent backups and failed-job path on Actions. Next-device restart counts, normal wallpaper and StandBy pending. |
| P1 · iPhone window brightness | [Upstream #2355](https://github.com/tiann/iDroid/pull/2355), 2d7ffc75; signed replay b60627c9. Author reports Pixel 10 Pro control-center slider tests. | Manually enabled, foreground iPhone window only; Ambient keeps priority. Pause/PiP release, disconnect clears. Custom/follow-system preferences and global Android brightness are preserved. | [Ownership and same-package checks](guest-window-brightness.md): real-method JVM callbacks, full Android compile, registry/IOKit/socket regression on Actions; Next device pending. |
| P0 · Memory pressure | A process name alone cannot establish that a widget is idle. | [Pressure scan](../../kernel/proc.cpp) shares one buffer in pid 1 and ignores incomplete samples. The existing 12% and 6% thresholds remain in force. | Verify restarts and available memory under pressure. Earlier ZRAM shedding needs reliable image and host process identity. |
| P0 · Sustained use | [OneiOS measurement notes][bench] require motion evidence. Hold resolution, wallpaper and brightness fixed. | Record panel, guest, unique presentation and content rates separately, including pauses over 50 ms. | Thirty-minute first vs last windows pending. Report thermal level, memory pressure and power state. |
| P0 · GPU control ring | The host serializes lifecycle commands and presents across clients. | [Full-ring waits](../gpu/control-ring.md#backpressure) recheck available bytes on interrupts and retain timed retries for silent takes. | Host simulation only. Compare ring occupancy and posting lock delays with frame gaps on a device. |
| P0 · First swap after idle | Android's CPU/GPU workload notification needs an available hint session and API. | [Host experiment](../../gpu/host/frame_hint.hpp): `--early-frame-hint` moves the resume request ahead of a validated combined swap's pending event wait, off by default. | [Host checks](../../tests/host/framehinttest.cpp) only. Verify accepted calls, wait times and distinct pictures after idle in the regular app at native resolution. |
| P0 · Workqueue backlog | Hosted XNU CPU scheduling differs from Maple's host pthread pool. | [Pending admission](workqueue.md) preserves the oldest eligible request without scanning the backlog. | Host differential tests and microbenchmarks only. Measure pending depth and wake-to-run on device before attributing any frame gap to this path. |
| P0 · Workqueue dispatch | Compare at the same input rate and registration count. | The [collector](../../kernel/kevent.cpp) skips a second scan when the first covers every eligible event and the queue stays drained. | [Host Mach replay](../../tests/host/keventservicetest.cpp) with `--bench` improved at 32–1024 registrations and was slightly slower at one. Measure live queue depth and input-to-submit time on device. |
| P0 · Network and Store | [ASoftware Android][store] reports catalog browsing with the [add-on][addon-code]. [Sign-in, download and purchase][store-limits] remain open. [OneiOS][limits] reports Store launch. [#140][activation] merged at `67cb6ae6` and covers [release packaging][packaging]. Download and first launch need separate evidence. | [NetworkCheck](../../app/src/dev/idroid/panel/NetworkCheck.java) and Private DNS policy. Use ordinary Store UI and distinguish account requirements. | Guest DNS and HTTPS passed on cellular. Today and Games still failed in the earlier Store check. Retest catalog, sign-in, acquisition, download, registration, first launch and Music separately. |
| P0 · IPA import | [Ipa27][ipa] handles local packages. Use a developer-provided ARM64 app. | [Installer](../../app/src/dev/idroid/panel/Installer.java) and localized receipts. Keep unknown lengths indeterminate. | Host tests passed for history, space and job recovery. Test opening an installed app after restart. |
| P0 · Updates and data | [HostedStoreSeed][seed] checks data compatibility. [HostedUpdate][update] stages components and journals replacement. | [GuestFiles](../../app/src/dev/idroid/panel/GuestFiles.java) refreshes packaged components. Check interruption using a disposable root. | In-place updates retained the working guest. Test interrupted staging, recovery and rollback before claiming equivalent behavior. |
| P0 · IOConnect replies | The hosted MIG path previously built an intermediate vector even for scalar-only replies. | [MethodReply](../../kernel/method_reply.h) writes into the private MIG buffer for simple 2865/2866 replies that fit. Other replies keep the existing path. | Offline byte comparisons cover padding, scalars and short destinations. Measure call counts and input-to-first-submit latency on device. |
| P0 · Location | Upstream [#888 by ash-iir and wwrrj][gps] landed in 60c2755. Retain one bridge. Require Android permission and an authorized guest reader. | [LocationLink](../../app/src/dev/idroid/panel/LocationLink.java) forwards foreground fixes. Guest [daemon](../../guest/location/idroid-location.m) supplies locationd. | Real fix reached the kernel. Synthetic ordering and age tests passed. Check guest authorization, app delivery and revocation without retaining coordinates. |

## Sharing and hardware

The OneiOS S24 Ultra reports below refer to its rooted stack. Where the source
does not identify the exact session or direction, leave that detail open. A
pending result means there is no same-phone end-to-end pass in this run.

| Priority and feature | Reference and requirements | Next path and gap | V2505A observation and next check |
| --- | --- | --- | --- |
| P1 · Wi-Fi and Bonjour | [Overlay][overlay] uses a virtual network. OneiOS [Wi-Fi][wifi] can use supported real hardware. | [Wi-Fi state](../../app/src/dev/idroid/panel/WifiLink.java), [guest IPv4 metadata](../../kernel/bsd_net.cpp) and a [foreground mDNS receive window](../../app/src/dev/idroid/panel/MdnsWindow.java). [DNS lookup](../../guest/dns/idroid-dns.c) is not DNS-SD browsing. | User confirmed Wi-Fi working. Phone loopback passed multicast interface, join/leave and IPv4 destination/interface checks. The window is tested offline only. Check the actual guest socket path, first reply, peer discovery and removal on an isolated LAN. |
| P1 · Guest Bluetooth | The [ASoftware overlay][overlay] leaves hardware ownership with Android. OneiOS [hosted mode][hosted] has different privileges. | [Native bluetoothd bridge](../bluetooth.md): phone only, Android 12+, opt-in, Nearby devices, one BLE central GATT client. Android 14+ system media picker is separate from guest pairing. | V2505A: switch and discovery on app d8770621 (engine revision unrecorded); user confirmed headset playback via Android (app and engine revisions unrecorded). On app cec83bc9 (engine revision unrecorded), supplying the missing SystemConfiguration name fixed the native label after restart. Verify automatic seeding on a fresh root, peripheral cancel/retry, actual HID input and GATT transfers. |
| P1 · AirDrop | OneiOS [S24 Ultra report][one], [AWDL][awdl] and [Wonder probe][wonder-probe]. [ASoftware overlay][overlay] excludes direct Bluetooth HAL access. Its [Wi-Fi driver][awdl-settings] rejects AWDL settings. | BLE central is not advertising. LAN mDNS, guest share sheets and Android sharing do not provide an AWDL interface. | V2505A: Android shell saw a live Wonder module, but one AP-capable radio and no matching Wonder radio in read-only GET_WIPHY dumps (Wi-Fi off once, on twice). This measures visibility, not permanent hardware support. Still need a supported backend, discovery, consent and bidirectional file checksums. |
| P1 · AirPlay | [OneiOS][one] reports TV mirroring. Requires discovery, negotiation, video encoding and a receiver. | Confirm a usable local service path and encoder. | Pending. Check video, audio, disconnect and reconnect on a test TV. |
| P1 · Local files and clipboard | [ASoftware][ipa] imports packages. Track [file selection][files] and [share extensions][share] upstream. | [Text clipboard](../../app/src/dev/idroid/panel/GuestClipboard.java), IPA input and log export exist. | Pending. Round-trip test text, a small document and a canceled transfer independently. |
| P1 · HEVC | OneiOS [encoder][encode] and [decoder][decode] use MediaCodec. Playback still has [reported limitations][limits]. | Check format negotiation, hardware path, timestamps and frame loss separately for encode and decode. | Pending. Use a local clip and verify decoded frames, audio sync and seek behavior. |
| P1 · Audio and haptics | [Overlay bridge set][bridges] includes both. | [Audio](../../app/src/dev/idroid/panel/AudioLink.java) and [haptics](../../app/src/dev/idroid/panel/HapticLink.java) are present. Audio and private panel relays request priority once per worker (tiann/iDroid#2667). | Speaker initialization observed. On a regular Android phone with a vibrator, check granted priorities, input latency, playback, route changes, vibration cancellation and duplicate pulses under load. |
| P1 · Battery and brightness | Overlay exposes battery and window brightness. OneiOS [light sensor][light] can drive automatic brightness. | [BatteryLink](../../app/src/dev/idroid/panel/BatteryLink.java) and [window policy](../../app/src/dev/idroid/panel/WindowBrightness.java) with an optional foreground ambient light listener. No global setting changes. | Pending. Compare charging state, manual brightness, ambient response and background restoration. |
| P1 · Camera, torch and motion | [OneiOS camera][camera] reports preview issues. Android app access requires camera permission and available hardware. | [Camera2 provider](../../guest/camera/README.md), [torch](../../app/src/dev/idroid/panel/TorchLink.java) and [motion](../../app/src/dev/idroid/panel/MotionSensors.java). | User confirmed recording, preview and Photos playback. [CPU zoom](README.md#camera-scaling) improved in isolation. Recording lag, sensor axes and camera release still need validation. |
| P2 · Pen, keyboard and buttons | OneiOS [pen path][pen] requires a pressure-sensitive digitizer. [Input][input] also handles keys. | Upstream [#1359](https://github.com/tiann/iDroid/pull/1359) supplies the default Pencil HID path. The [iPad compatibility switch](../../app/src/dev/idroid/panel/PenContact.java) keeps pressure on ordinary touches instead. Neither pairs a Pencil. | Pending. Test the onscreen keyboard and volume keys. Mark absent hardware separately. |
| P0 · Cellular data and native indicators | [OneiOS cellular][cell] separates Android uplink sharing from the device-specific native modem in takeover mode. | Report real service state through native iOS UI only. Test the status bar, Control Center and Settings independently on loss and recovery. Host labels and custom controls are excluded. | [Android registration and signal callbacks](README.md#cellular-service-boundary) verified; guest DNS and HTTPS passed. PS/WWAN changes refresh NECP in offline tests only. No CoreTelephony service provider in the prepared launch cache. All three native surfaces remain open. |
| P2 · Calls, SMS and hotspot | [OneiOS cellular][cell] is experimental, board and firmware specific. [Hotspot][hotspot] is incomplete. | Android-provided connectivity is distinct from direct modem control. | Pending. Verify voice, messaging and tethering independently. |
| P1 · Return to Android | [OneiOS recovery][return] restores services after takeover. | Next runs within an Android app. Exercise background, resume and clean shutdown. | Returned to the launcher between test builds. Check audio focus, screen brightness and a subsequent boot. |

### Cellular provider boundary (offline tests only)

Both the phone's [route watcher](../../app/src/dev/idroid/panel/PacketRegistration.java)
and the opt-in reader follow Android's [active data subscription](https://developer.android.com/reference/android/telephony/SubscriptionManager#getActiveDataSubscriptionId()).
A temporary switch may leave the preferred SIM and IP route unchanged.
On Android 13 only a foreground phone with a cellular IPv4 default watches
the line, for the route hint alone. On 14+ the foreground phone also watches
under Wi-Fi, VPN and without IPv4, independently of routing. It rechecks
ownership every two seconds on the main looper. On 14+ it checks the active
line before and after reading the pinned manager, then checks lease expiry.
A mismatch withdraws even under Wi-Fi. A stable binding keeps its
listener; no new permission, radio query or route write on a stable positive.
An unreadable binding or permission denial invalidates the old watch. A new
watch needs its own callback. This is not a deadline during a looper stall;
silent callback loss with readable, unchanged IDs and switches entirely
between observations can still go undetected.

On 14+ one PS/WWAN entry supplies the raw registration predicate and, if
registered, LTE or NR when known. No display override, signal estimate or
subscription identifier. IDPS shares the same-UID battery stream. The
[kernel](../../kernel/cellular.h) expires ownership after five seconds of
boot time or on disconnect. The lease dates an ownership check, not a radio
measurement. A new callback is needed after expiration.
On Android 14+, the five-second limit starts when the app receives the
callback. It includes time in the main queue and the ownership check.
A timeout retires the listener even before the first lease. Delays inside
Android before delivery to the app remain outside this check.

The [Next guest service](../../guest/cellular/idroid-cellular.c) starts on
demand, independently of DNS and Apple services. Only its entitled phone
binary reads net.idroid.cellular. The [native subscriber](../../guest/cellular/subscribe.c)
and provider require each other's Next-only entitlement. The provider dates a
full snapshot each second while watched. Watch v3 includes the host lease's
remaining duration in the 16-byte snapshot. Update kernel, provider and
subscriber together. The subscriber uses the earlier of host expiry and
the three-second transport deadline. Late snapshots withdraw. Queued CT
reads check the deadline before and after the lookup. A fresh sample after
expiry restarts observation even if the line looks unchanged.
The serial callback carries the connection and first sample time of the
continuous registration. Silent renewals refresh the deadline without
restarting CT. A lease gap retires the old observation first, even if the
same line returns on the same connection before the expiry timer runs.
An all-zero snapshot withdraws, not "no SIM". On interruption, malformed
data or three seconds of silence, discard the session and resubscribe. Queued
callbacks from the retired session are ignored. This is not a lossless event log.

Build both programs with scripts/build-cellular.sh. In the matching phone
bootstrap domain, explicitly start /usr/libexec/idroid-ctwatch --follow.
There is no client launch job. Only a registered observation arms the
[read-only CT observer](../../guest/cellular/idroid-ctwatch.m). Check for
feed=withdrawn on ambiguity, feed=not-registered for an explicit negative
and feed=lost on transport failure. Reconnect must deliver a fresh snapshot.
CT callbacks invalidate reads; no service key is logged. ct=entry-unmapped
means only that CT returned an entry for its own active key. It does not
bind an Android subscription. No CommCenter publisher, Apple entitlement
change or native UI result is claimed. Run test_network_link.py, sensorstest
and TestCellularJob. Actual XPC admission and CT delivery still need a guest.

The draft also supplies an [opt-in raw native CT receiver](native-cellular-ingress.md),
not another observer. `kGetDataStatus` can read the existing lease's known RAT;
withdrawal, expiry and unavailable source omit it. Unsupported writes fail and
unknown SIM, identity, signal and attachment fields stay absent. Its default-off
job preserves any existing owner and Wi-Fi. Anonymous real-XPC tests exercise
the production receiver, but a real native subscription context, native change
delivery and all three system surfaces remain unverified.

The installed-firmware `ctnative` run on `10807727` reaches the actual
`CTTelephonyNetworkInfo` descriptor query: two
`getDescriptorsForDomain:completion:` requests precede any context read.
An anonymous test owner returns an explicit missing-mapping error, and the
framework exposes no active line. This is a native consumer negative control,
not a production context publisher. See [the exact selector and CI evidence](native-cellular-ingress.md#selected-native-requests-and-the-source-boundary).
The independent device-level data query on `e3dc2da3` instead returns `ENODEV`
before any data/context/envelope delivery; it is recorded as a compatibility
boundary and does not validate the raw receiver or a native line publisher.

The [publication contract](../../guest/cellular/publication.h) runs in
[sensorstest](../../tests/host/sensorstest.cpp), not in a deployed daemon.
It defines Next-side ordering, not an Apple protocol. A live observation
without independent proof of the same native context stays unmapped. A
request is not a receipt. Proof must cover the current registration interval.
Loss, expiry or a changed owner requires confirmed
withdrawal before rebinding, even when a late reply matches the old request.
The backend that verifies this association and confirms writes is missing.
With the same callback times, the production encoder emits identical
records for a reattachment and a switch to another line on the same RAT.
The network handover test checks the full sequence including withdrawal
and renewal. A native owner must independently establish the new association
each time. No stable subscriber identifier crosses this interface.

On the same phone guest, leave Wi-Fi intact. First check both [bootstrap
lookups](README.md#cellular-service-boundary) and follow a real same-RAT
switch, loss and recovery without Root. A send right alone is not a reply.
Only if access is limited and separately authorized on an already rooted
host, compare the prepared guest's service owner counts, disabled flags,
baseband node presence and process liveness read-only. Record counts and
booleans only. Host visibility neither supplies a guest provider nor proves
line ownership. Verify the status bar, Control Center and Settings separately.

The separate [test reader](../../guest/cellular/packet_service.h) samples Android's
[PS/WWAN registration predicate](https://developer.android.com/reference/android/telephony/NetworkRegistrationInfo#isNetworkRegistered())
once per open, not the default IP route. Only the entitled `/usr/local/bin/psreader`
test may read it. No SIM, subscription identifier, carrier or location crosses
the socket. Only a foreground phone on API 34+ with the test program starts a
listener. Recheck the file at activation, request and delivery, not by polling:
idle removal is noticed on the next activation or request. The one-second
deadline also applies when the main looper stalls. No callback until a
request, no new permission, and no persistent registration to withdraw.

Run `python3 -B tests/host/test_packet_service.py` on Linux for callback and
packet replay. For later hardware verification, stage the ad-hoc test from
`scripts/build-guest.sh` before bringing the matching phone APK to the foreground.
Run the reader separately for loss, recovery, active-data switch and a Wi-Fi
default. Exit 0/1 means observed registered/not registered, not internet access.
Exit 2 means unknown (including airplane mode, radio power off, permission
failure, ambiguous PS records, a binding mismatch or callback timeout);
3 means no usable transport or response. An explicit radio power-off event
also withdraws the route's PS evidence without changing its transport.
Reopen after each transition. A snapshot is not a persistent session, and
switches entirely between observations are not detected.

There is still no verified way to bind that observation to a CommCenter
subscription and deliver withdrawals. The [CoreTelephony getter](../../tests/guest/ctgetter.m)
is a separate downstream check. Neither reader proves a service reply or a
change on any of the three native surfaces.

In a booted guest with a bootstrap port, run `/usr/local/bin/ctgetter active`
from the matching guest test build. This mode reads public CoreTelephony
properties only. It reads the active key before and after one RAT dictionary
lookup. It reports the result code, never keys, counts, carrier or RAT values.
Exit 0 means both keys were nonempty and equal and the lookup yielded a
nonempty value, not that an Android subscription was bound. Exit 10 means no
usable bootstrap, 22 failed initialization, 24/26 a nil/empty dictionary,
25 an exception, 29 a changed key, 30 no active key, 31 no usable matching
entry, and 124 a timeout. Repeat after each real
switch, loss and recovery. This one-shot check cannot detect an intervening
switch back or distinguish two stable keys across separate runs.

Use `ctgetter observe-active` to follow a real switch, loss or recovery
within a two-second window. A data-service delegate callback or RAT notification
triggers a fresh active-key lookup at the end of the window. The exit status
describes only the fresh read. A quiet window returns 27, an incomplete
observer 28 and invalidation during the refresh 29. The delegate ignores
the supplied identifier. Neither signal establishes Android line ownership.

[android]: https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/README.md#L237-L254
[service]: https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/app/src/main/java/com/asoft/ios/HostedService.java#L443-L482
[run]: https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/app/src/main/java/com/asoft/ios/HostedRun.java#L152-L174
[history]: https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/README.md#L3-L12
[pins]: https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/kernel/pins.sh#L6-L27
[manifest]: https://github.com/alpersamur3/asoft-ios-android/blob/e51f22b0915c0a8221f25ebc3b45b9cda9234e97/app/src/main/assets/hosted/runtime.json#L4-L16
[metal]: https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/app/src/main/assets/hosted/runtime.json#L26-L39
[native]: https://github.com/Droid-VM/NativeMetal/blob/b0d6a07a3da3e23486593aff235904177e94a3ff/bridge/NativeMetalBridge.rs#L17-L23
[gpu-kernel]: https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/kernel/tool/crates/oneios-kernel/src/build_oneios_gpu.rs#L297-L304
[qemu]: https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/README.md#L258-L276
[reims]: https://github.com/alpersamur3/qemu-sptm/blob/e2e56280450fadcf1419c122f4d59c17fd12ad49/hw/arm/vresearch_pvg_reims.c#L704-L718
[one]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/README.md#L38-L48
[oneos]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/.gitmodules#L1-L4
[session]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/oneos/interface.md#L159-L166
[hosted]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/architecture.md#L114-L118
[handoff]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/idroid-frame-handoff.md
[arch]: ../architecture.md
[direct]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/runtime/display/src/xhd/direct.rs#L164-L196
[speed]: https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/engine/runtime/xnuhost/src/config.c#L611-L623
[s26]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/s26.md#L113-L118
[s26u]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/s26-ultra-backport-audit.md#L5-L10
[lane]: https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/engine/runtime/xnuhost/src/virtio_gpu.c#L1059-L1118
[lanes]: https://github.com/steelbrain/reims-vgpu/blob/abc5591f05303feed659d4236edfdef15c03aec7/crates/reims-vgpu-graphics/src/device/lanes.rs#L1-L17
[bench]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/phone-benchmark.md#L17-L21
[history-s25]: https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/ROOTED-MODE-CREDITS.md#L257-L264
[addon]: https://github.com/alpersamur3/asoft-ios-android/blob/e51f22b0915c0a8221f25ebc3b45b9cda9234e97/README.md#L209-L216
[addon-code]: https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/app/src/main/java/com/asoft/ios/HostedAddon.java#L415-L433
[activation]: https://github.com/akshaynexus/OneiOS/pull/140
[packaging]: https://github.com/akshaynexus/OneiOS/blob/67cb6ae6c491c2398b543fdd2d50b9632b198524/scripts/release/release.sh#L271-L278
[store-limits]: https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/README.md#L108-L109
[store]: https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/README.md#L174-L182
[ipa]: https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/app/src/main/java/com/asoft/ios/Ipa27.java#L1164-L1191
[seed]: https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/app/src/main/java/com/asoft/ios/HostedStoreSeed.java#L9-L26
[update]: https://github.com/alpersamur3/asoft-ios-android/blob/5099467d6034643e5f3ea22b377a6361ac0d8241/app/src/main/java/com/asoft/ios/HostedUpdate.java#L14-L27
[gps]: https://github.com/tiann/iDroid/pull/888
[overlay]: https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/engine/runtime/xnuhost/src/config.c#L335-L360
[wifi]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/hardware.md#L628-L635
[awdl]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/hardware.md#L1800-L1802
[wonder-probe]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/runtime/bridges/wifi/awdl.rs#L170-L195
[awdl-settings]: https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/kernel/hosted-patches/net/OneiOSWifi.cpp#L503-L516
[files]: https://github.com/tiann/iDroid/pull/886
[share]: https://github.com/tiann/iDroid/pull/1295
[encode]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/runtime/bridges/encoder/backend_ndk.rs#L2-L9
[decode]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/runtime/bridges/encoder/decode_ndk.rs#L2-L9
[limits]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/README.md#L159-L162
[bridges]: https://github.com/alpersamur3/asoft-hosted/blob/1fdda34971a6e85e234e20c5048365165d9d9fed/engine/runtime/xnuhost/src/config.c#L350-L360
[light]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/hardware.md#L5572-L5578
[camera]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/hardware.md#L4067-L4073
[pen]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/runtime/xnuhost/src/pen.rs#L3-L15
[input]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/runtime/xnuhost/src/input.rs#L2-L10
[cell]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/cellular.md#L248-L267
[hotspot]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/hardware.md#L1197-L1198
[return]: https://github.com/akshaynexus/OneiOS/blob/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/docs/architecture.md#L128-L132
