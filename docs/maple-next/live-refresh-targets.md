# Live display refresh targets

Port of tiann/iDroid #2612, eepytofu's signed `33678414` and `b7a75155`, merged
upstream as `731f2656`, inspected at `c7c80b96`. Original author/DCO are preserved.
This is independent of #2605 touch delivery, #217 and first-pull diagnostics.

The app forwards the active physical display's effective refresh period over IDRR.
API 36 refresh events, power/thermal callbacks and the existing one-second foreground
poll keep it current. Idle LTPO dips are filtered; sustained frames or reported caps
can relax the ADPF target, and recovery to the active mode is immediate. Switching
display IDs clears the prior display's selection/flow history. Refresh-only events
do not re-run rotation layout.

Only ADPF targets are clamped. Guest refresh selection, frame pacing, Next same-rate
drag/lift/re-press tickets, native resolution, shader work, waits, dependencies and
resource release remain unchanged. Next present epochs, hide/refusal and frame
diagnostics are retained. No thermal override, root or global setting write is used.

IDRR accepts 30..480 Hz periods. Older hosts ignore this unknown packet; older apps
leave the new host's period unset, preserving its previous target. The sender retries
EINTR, leaves EAGAIN unpublished for a later retry, and resends on reconnect. Malformed
packets do not replace a valid host target. This requires matching app Java/JNI and
rebuilt GPU Host for the feature; Rust, guest Metal bundle and wire version are unchanged.

Actions runs upstream policy/packet/display-switch tests, the real JNI setter/sender
with backpressure and reconnect, a removed-reset negative control, and the real Java
display callback. It compiles the actual Android Java and NDK JNI/Host objects. These
tests prove CPU contracts, not physical panel mode changes or frame-rate improvement.

Upstream reports Battery Saver 120→60→120 behavior on a POCO/MediaTek device and no
idle transitions. Next/Adreno acceptance remains pending on the unified candidate:

1. Record actual panel mode/render rate, guest rate, ADPF target and thermal state.
   At matched 120 Hz verify original exact/glide/change follow, lift and reversals.
2. Compare foreground idle and motion separately, then user-controlled Battery Saver
   on/off; verify target relaxation/recovery without spurious relayout or extra touches.
   Do not induce overheating or override Android's thermal limits.
3. If an external display is available, switch slow external→idle phone→active phone,
   rotate both ways, disconnect/reconnect and verify correct geometry/touch/fences.
   Displays below 30 Hz are outside the packet range and remain a separate case.
4. Keep original quality and normal non-root operation. Compare full and sustained
   windows, first/reversal median/P90, distinct frames and CPU/thermal tails; separate
   upstream author reports from same-device evidence.

Rollback this focused PR and rebuild app/JNI/Host. Keep user data, the existing 120 Hz
selection and Next pacing; an older compatible peer can still use the unchanged link.
