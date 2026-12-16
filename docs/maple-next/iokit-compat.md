# IOKit compatibility: display, registry and unsupported replies

Source range: [tiann/iDroid aece28c4..b8ea4818](https://github.com/tiann/iDroid/compare/aece28c4...b8ea4818). Initial Next inspection: 7ae4878a. The PR records the tested revision and Actions runs.

| Input | Previous behavior and expected result | Evidence to collect |
| --- | --- | --- |
| [#2386](https://github.com/tiann/iDroid/commit/5c13d12fc119ed2231e19da347d99f8a55e16aa7) | The CPU scaler could accept work with a GPU event it would never signal. Reject tagged event ports and Metal-enabled backboardd; preserve ordinary CPU transfers and the GPU exclusion. | `iokittest`: synchronous method, tagged scalar and final in-band word, exact process name, exclusion and CPU call count. |
| [#2259](https://github.com/tiann/iDroid/commit/cdb7b5274559236a7e06fb4119f1b203569e89d4) | Resolve IOService:/ to the platform expert, align APFS and media size, expose the CPU brand and decode the shifted 27.3 SwapEnd fields. Event values stay at 0x50 and 0x78. | `iokittest`: root lookup, disk size and both cursor and desktop layouts. Verify the brand separately in the guest; `sysctltest` covers OID reply handling only. |
| [#2493](https://github.com/tiann/iDroid/commit/4fbfa12827a4ff16441fcd841c7d922fb3139bb1) | Selector 43 returned a successful empty blob. Report unsupported (0xe00002c7) with no payload. | `iokittest`: selector 43 and adjacent behavior via the existing device-state selector 17. |

Next #154 keeps its combined swap completion and unconfirmed reply handling. The new sysctl entry is appended to keep existing synthetic OIDs stable. #157 edits the separate location and counter paths. Validate `build-ikernel`, `build-host`, `local` and the Next gate in Actions. A passing mock cannot confirm an actual GPU fence or guest application fallback.

## Shared device window (pending)

Use the ordinary non-root app on V2505A with native resolution, matching guest image, driver, refresh, wallpaper and thermal state. Record baseline and candidate SHAs and APK checksums; preserve app data and the prior package. Reuse an approved shared capture or the assigned device window.

1. Repeat a Home transition, notification pull and layered video playback before, during and after display mirroring or recording. Disconnect and reconnect. Check motion, overlay pixels, event completion and any stuck frame. Record P99, gaps over 50 ms, sample count and capture gaps per window.
2. On the matching macOS guests compare 27.2.1 and 27.3 desktop updates, cursor-only moves and hide, and cursor plus desktop changes. Check About This Mac, APFS size and `sysctl -n machdep.cpu.brand_string` (Apple M1; Apple Silicon on iOS). Record presence only for identifiers.
3. For a caller requesting a reference key, verify unsupported reaches the caller and record whether it recovers. Keep device and key data out of logs. If unavailable, mark this and any missing guest profile unverified.

On regression roll back the candidate to the recorded prior package; revert the focused merge without removing #154 or #157.
