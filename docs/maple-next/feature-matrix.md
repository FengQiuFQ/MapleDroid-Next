# Feature evidence for Maple-iDroid-Next

Our first target is a stock Android app on the vivo V2505A (SM8850, Adreno 840).
Keep native rendering resolution and Android thermal management. Start each
comparison on the same guest image. See [device measurements](README.md) for
build identities, workloads and the limits of the current results.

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
| P0 · High refresh | The [S25 Ultra inertia test][speed] reported 72–76 FPS at native size and 92–96 at 2/3 width and height on 2026-11-17. Release correspondence is open. [OneiOS S26][s26] configures 120 Hz. [S26 Ultra][s26u] has a 60 Hz guest on a 120 Hz panel. | [RefreshMode](../../app/src/dev/idroid/panel/Gpu.java) offers Auto, 120, 60 and 30 Hz. Confirm actual modes during motion. | On the same 120 Hz panel, [large steps](README.md#settings-scroll) fell from 119/600 with Auto (144) to 1/600 at 120. Retest onset, reversals and the half-rate tail. |
| P0 · GPU and animated wallpaper | [ASoftware][lane] separates compositor and bulk work. Next already separates [contexts, blocks and presents][lanes]. | Patches 0046 and 0047 address interpolation and ordering after #1650. Keep the read barrier. Profile repeated pipeline requests separately from GPU execution. | On Next `0ac1f3a8` the full-size Mercury draw group took 7.0 ms median on each of three pulls. [Long gaps](README.md#notification-shade) also contain time with no recorded GPU work. Check Safari blending. |
| P0 · Launch, memory and scheduling | [ASoftware session][service] prepares data before boot. Match pressure and thermal state. | Stream mapping scans in [memobj](../../kernel/memobj.cpp). Measure CPU, allocator, queue and callback intervals with overlap removed. | The Settings list became clear in 410–448 ms on `4b2f6114` using command-end timing. Classify process residency and measure real release to input readiness. |
| P0 · Sustained use | [OneiOS measurement notes][bench] require motion evidence. Hold resolution, wallpaper and brightness fixed. | Record panel, guest, unique presentation and content rates separately, including pauses over 50 ms. | Thirty-minute first vs last windows pending. Report thermal level, memory pressure and power state. |
| P0 · Network and Store | [ASoftware Android][store] reports catalog browsing with the [add-on][addon-code]. [Sign-in, download and purchase][store-limits] remain open. [OneiOS][limits] reports Store launch. [#140][activation] merged at `67cb6ae6` and covers [release packaging][packaging]. Download and first launch need separate evidence. | [NetworkCheck](../../app/src/dev/idroid/panel/NetworkCheck.java) and Private DNS policy. Use ordinary Store UI and distinguish account requirements. | Report parsing passed. Live DNS, TLS, catalog, sign-in, acquisition, download, registration and first launch each need a result. Repeat Music separately. |
| P0 · IPA import | [Ipa27][ipa] handles local packages. Use a developer-provided ARM64 app. | [Installer](../../app/src/dev/idroid/panel/Installer.java) and localized receipts. Keep unknown lengths indeterminate. | Host tests passed for history, space and job recovery. Test opening an installed app after restart. |
| P0 · Updates and data | [HostedStoreSeed][seed] checks data compatibility. [HostedUpdate][update] stages components and journals replacement. | [GuestFiles](../../app/src/dev/idroid/panel/GuestFiles.java) refreshes packaged components. Check interruption using a disposable root. | In-place updates retained the working guest. Test interrupted staging, recovery and rollback before claiming equivalent behavior. |
| P0 · Location | [ash-iir and wwrrj, #888][gps] require Android permission and an authorized guest reader. | [LocationLink](../../app/src/dev/idroid/panel/LocationLink.java) forwards foreground fixes. Guest [daemon](../../guest/location/idroid-location.m) supplies locationd. | Real fix reached the kernel. Synthetic ordering and age tests passed. Check guest authorization, app delivery and revocation without retaining coordinates. |

## Sharing and hardware

The OneiOS S24 Ultra reports below refer to its rooted stack. Where the source
does not identify the exact session or direction, leave that detail open. A
pending result means there is no same-phone end-to-end pass in this run.

| Priority and feature | Reference and requirements | Next path and gap | V2505A observation and next check |
| --- | --- | --- | --- |
| P1 · Wi-Fi and Bonjour | [Overlay][overlay] uses a virtual network. OneiOS [Wi-Fi][wifi] can use supported real hardware. | [WifiLink](../../app/src/dev/idroid/panel/WifiLink.java) reports state to [en0](../../kernel/wifi.cpp). The [DNS daemon](../../guest/dns/idroid-dns.c) resolves names. [IPv4 socket options](../../kernel/bsd_net.cpp) now translate multicast interface, TTL, loop, join and leave. Android Wi-Fi filtering and guest discovery still require a handset. | `8a012c82` observed Android Wi-Fi off and idle with an effective IPv4 address. The bridge tests passed. Verify association, handover and Bonjour discovery separately. |
| P1 · Bluetooth and AirDrop | OneiOS [S24 Ultra report][one] and [AWDL][awdl] require BLE, compatible Wi-Fi and peer support. [ASoftware overlay][overlay] excludes direct Bluetooth HAL access. Its [Wi-Fi driver][awdl-settings] rejects AWDL settings. | [Clip documents](#clip-documents-and-bluetooth) use Android sharing. Bluetooth pairing remains in Android. Guest HCI, BLE discovery and AWDL are open. | Pending. Test discovery, consent and file checksum in both directions with a compatible peer. Record which system performed the transfer. |
| P1 · AirPlay | [OneiOS][one] reports TV mirroring. Requires discovery, negotiation, video encoding and a receiver. | Confirm a usable local service path and encoder. | Pending. Check video, audio, disconnect and reconnect on a test TV. |
| P1 · Local files and clipboard | [ASoftware][ipa] imports packages. Track [file selection][files] and [share extensions][share] upstream. | [Text clipboard](../../app/src/dev/idroid/panel/GuestClipboard.java), IPA input, log export and single-document exchange through iDroid Clip exist. | Pending. Round-trip test text, a small document and a canceled transfer independently. |
| P1 · HEVC | OneiOS [encoder][encode] and [decoder][decode] use MediaCodec. Playback still has [reported limitations][limits]. | Check format negotiation, hardware path, timestamps and frame loss separately for encode and decode. | Pending. Use a local clip and verify decoded frames, audio sync and seek behavior. |
| P1 · Audio and haptics | [Overlay bridge set][bridges] includes both. | [Audio](../../app/src/dev/idroid/panel/AudioLink.java) and [haptics](../../app/src/dev/idroid/panel/HapticLink.java) and optional Bluetooth media routing. Verify the actual sink after reconnect. | Speaker initialization observed. Verify playback, route changes, vibration cancellation and duplicate pulses. |
| P1 · Battery and brightness | Overlay exposes battery and window brightness. OneiOS [light sensor][light] can drive automatic brightness. | [BatteryLink](../../app/src/dev/idroid/panel/BatteryLink.java) and [window policy](../../app/src/dev/idroid/panel/WindowBrightness.java) with an optional foreground ambient light listener. No global setting changes. | Pending. Compare charging state, manual brightness, ambient response and background restoration. |
| P1 · Camera, torch and motion | [OneiOS camera][camera] reports preview issues. Android app access requires camera permission and available hardware. | [Camera2 provider](../../guest/camera/README.md), [torch](../../app/src/dev/idroid/panel/TorchLink.java) and [motion](../../app/src/dev/idroid/panel/MotionSensors.java). | Torch host test passed. Verify real toggles, preview, capture, rotation, sensor axes and resource release. |
| P2 · Pen, keyboard and buttons | OneiOS [pen path][pen] requires a pressure-sensitive digitizer. [Input][input] also handles keys. | Optional [iPad stylus pressure](../../app/src/dev/idroid/panel/PenContact.java) uses the existing touch child with a tip value. Check UIKit separately. No hover, barrel buttons or Pencil pairing. | Pending. Test the onscreen keyboard and volume keys. Mark absent hardware separately. |
| P2 · Cellular, calls, SMS and hotspot | [OneiOS cellular][cell] is experimental, board and firmware specific. [Hotspot][hotspot] is incomplete. | Android-provided connectivity is distinct from direct modem control. No native telephony parity established. | Pending. Separate data, voice, messages and tethering. Record unavailable hardware and permissions explicitly. |
| P1 · Return to Android | [OneiOS recovery][return] restores services after takeover. | Next runs within an Android app. Exercise background, resume and clean shutdown. | Returned to the launcher between test builds. Check audio focus, screen brightness and a subsequent boot. |

### Clip documents and Bluetooth

Use matching panel, kernel and Clip builds. In phone settings open the file
sharing row, install the updated iDroid Clip (1.1) and launch it once. Use a
disposable test document. The guest Files app should expose the Clip folder.

1. Put one file at the top level of Clip in Files. Choose it in the panel,
   then pick a target on the [Android sharesheet](https://developer.android.com/training/sharing/send).
   A read-only snapshot can be opened for ten minutes. Cancel once and verify
   the original remains unchanged. No guest directory is granted to a recipient.
2. If the host supports [Quick Share with AirDrop](https://support.google.com/android/answer/9286773?hl=en),
   test an Apple peer with both users present. Also test a Bluetooth transfer
   if the system offers it. Confirm receipt and compare hashes at the destination.
   Opening the chooser does not establish a successful transfer.
3. In reverse, accept a file in Android, pick it for import and open it in
   Clip's folder in Files. Verify the hash, a name collision and cancellation.
   Limit one regular file to 64 MiB. No automatic import or overwrite.
4. Pair a headset in Android. Enable the media preference and test play,
   unplug, reconnect and two simultaneous outputs. Only a single available
   A2DP or LE media sink is requested. Android may choose a different route,
   including the speaker. No call audio is requested.

These paths require no root or direct controller access. They leave guest
Bluetooth pairing and native AirDrop unresolved. Neither a Wi-Fi association
nor a multicast socket establishes an AWDL link. The [OneiOS Bluetooth driver](https://github.com/akshaynexus/OneiOS/tree/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/drivers/bluetooth)
and [AWDL stack](https://github.com/akshaynexus/OneiOS/tree/c801314e0f97ca7f1fbd4cc4446667c5462ecf19/drivers/net/awdl)
are hardware references. No same-device end-to-end results are available yet.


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
