# Ready display-event release path

`Host::display_signal` runs after the compositor's successful window copy in
`gpulink::run_swap`. With an already imported event, the former path still
entered `display_event`: a registry preflight, a display-lifetime lock, a second
registry lookup, then a second lifetime lock for the actual SET publication.

The ready path now takes an exported, ready object ID under `lock_` and skips
that duplicate import lookup. Before posting, it still takes `display_lock_`,
rechecks that the port is ready and names the same object, and holds that lock
through SET publication and the host mirror. Cold imports use `display_event`
unchanged. No event is coalesced, no wait is removed, and a host mirror remains
distinct from device acknowledgement.

The source regression extracts the actual lookup, signal and unname methods.
For 128 ready releases it counts 128 lifetime-lock acquisitions instead of
256, and 384 host-lock acquisitions instead of 512; all 128 SET messages must
remain. These are operation counts, not a measured frame-rate improvement.
The previous production signal is the duplicate-lock negative control. Same
name/different-object replacement, cancellation after the snapshot, concurrent
monotonic publication, cold import, cancelled import and host-only invalidation
remain covered. Removing the snapshot identity check must fail independently.

Run the existing GPU Host source QA in GitHub Actions. It also executes the
display wait/copy/release, control reply-owner and Surface reuse regressions,
then builds the Android Host object. No local build or separate APK is needed.

For the next coordinated candidate rebuild only GPU Host; guest, JNI, wire,
GPU libraries and series are unchanged. Preserve resolution, wallpaper, user
refresh choice and thermal conditions. Use the shared notification pull/close
and rapid-reversal sequence, recording complete gesture and sustained-motion
windows separately. Count distinct pictures, first meaningful movement,
intervals above 50 ms, repeated content and stale-surface flashes. Compare the
same existing opt-in numeric swap flow when a wait needs attribution; this
change does not identify the older 21.780 ms driver-start interval.

Rollback the focused PR merge and rebuild Host. Keep #291's lifetime checks,
#254's Surface index, #267's bounded signal batches and #271's completion gate.
