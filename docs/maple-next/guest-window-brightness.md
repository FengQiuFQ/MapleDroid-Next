# iPhone window brightness feedback

Ported from tiann/iDroid #2355, source `2d7ffc752d7426b3d7a5f21984844134ead93c2e`,
using signed replay `b60627c9a7da861453e5c9cf8fd7b2fcdbc5faca`. Everett's authorship
and sign-off are retained. The upstream author reports physical Pixel 10 Pro tests;
those results are not Next/V2505A acceptance.

The phone registry exposes the existing backlight interface to CoreBrightness, including
older prepared roots without a retained DeviceTree. An integer
DisplayBrightnessSliderPosition in 0..65536 is relayed in the fourth word of the existing
16-byte little-endian IDPW header as position + 1. Zero still means unavailable for old
kernels. Power, refresh rate, picture and cursor framing remain unchanged. A new panel
connection receives the current value. Brightness-only changes do not replay Android's
power/refresh/frame handling.

## Window ownership

Use guest brightness is a phone-only setting, off by default. It affects only the
foreground, resumed, focused iPhone panel window. It never writes Android's global
brightness or requests WRITE_SETTINGS.

Ambient light retains priority when selected, including its existing custom/system
fallback while there is no valid light sample. Disable Ambient light to let an enabled
guest setting use the Control Center slider. This preserves both preferences and avoids
two concurrent writers. With the guest setting disabled, unavailable, or on another
device type, the saved custom/follow-system behavior remains the fallback. The existing
4% minimum window brightness is retained.

Pause, focus loss and PiP release the window override and unregister the light sensor.
The latest value from a live connection may be used when the foreground panel returns.
Disconnect and every new connection clear the previous value. Queued UI work rereads
current connection state; retired readers cannot replace a newer connection's value.
Settings and other windows continue to use their original custom/system settings.

## Actions and coordinated device acceptance

`Window brightness QA` executes the actual brightness-owner methods, panel connection
callbacks and IDPW decoder on a host JVM with synthetic window/sensor services. Its
negative control removes the foreground guard and must fail on a background override.
`Android source` compiles the complete real app and resources. The normal Test workflow
covers registry generation/migration, the actual IOKit property handler and hostlink's
socket framing (including cursor coexistence and reconnect). These fixtures do not
establish Android device behavior.

Build ikernel, fwprep/libfwprep and the Android app together through Actions in the
coordinated package. GPU Host, Rust GPU libraries, guest bundle and shaders do not change.
Huygens owns the following same-package acceptance, without installing another package
or changing the user's global brightness for the test:

1. Record package SHA, device/ROM, guest type and existing global brightness/mode.
   Confirm the new option is initially off and the saved custom/system choices remain.
2. With Ambient off, manually enable the option, drag the real iPhone Control Center
   slider in both directions, and correlate guest slider, hostlink value and the panel
   window override. Include the minimum and maximum; reread global brightness/mode.
3. Return to Android, cover the panel with Settings, enter/leave PiP and resume the
   focused panel. No background/PiP override should remain. Include a packet arriving
   during pause and while focus is lost.
4. Disconnect/reconnect and respring: old queued values must not flash on the replacement
   connection. Until a fresh value arrives, confirm the selected fallback.
5. Enable Ambient while guest brightness is also selected: valid light readings own the
   window. With no light sensor or denied sensor access, use the existing fallback.
   Disable Ambient and confirm the current guest slider can take over. Turn the guest
   option off and confirm the stored custom/follow-system choice returns unchanged.
6. Recheck iPad/watch/macOS normal brightness behavior, panel power, refresh rate, cursor
   packets, Wi-Fi/cellular connection and foreground/background audio. Physical devices
   not present remain explicitly pending.

Keep the same wallpaper, resolution and refresh rate for the following notification
first-motion capture. Use `shade-acceptance.md` to separate complete and sustained
windows; do not count a brightness bridge test as an FPS improvement.

Source rollback is an independent revert of this PR's merge. The option defaults off;
turning it off and returning to the panel restores the selected ordinary brightness
owner. No guest files or global settings are edited by this option.
