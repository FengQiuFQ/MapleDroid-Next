# Display producer completion snapshots

## Change and dependency boundary

`Host::take_display_ring()` receives the values of shared events held by the
display's listen queue. `display_wait()` tests those values before a combined
`gpulink::run_swap()` may present its source and release it after copying.

At baseline `5705586a6c97e344aaf8437ced60b6cb70005eaf`, every event record acquires
the same Host mutex, and every increased value broadcasts the same condition
variable. This change snapshots at most 64 signal records, advances **every**
object/value in the original order under one mutex acquisition, then broadcasts
once if any value advanced. A partial snapshot flushes before IRQ arming/recheck;
the already-consumed valid prefix also flushes before disabling a malformed ring.
There is no timer, extra thread or dynamically growing pending queue.

Records are copied before publishing reusable consumer space. The ring consumer
still advances before acquiring the Host mutex. Import, unlink and wait continue
to use that mutex and the existing monotonic-value/object-lifetime rules. Unknown,
unlinked and stale object IDs do not complete a newly imported event. Waiters
recheck their own target, disconnect and deadline after notification.

This removes redundant CPU locking/waking **after producer signals have arrived**.
It does not remove a Metal command, Vulkan submission, shared event, present,
resource hold or GPU dependency. It does not address the earlier 21.780 ms
commit-return-to-GPU-start observation, nor establish a frame-rate gain.

## Actions-only executable control

The existing **GPU Host source QA** workflow runs
`tests/host/test_display_signal_batch.py` after fetching the pinned GPU headers.
It compiles the real `take_display_ring`, `display_event`, `display_wait` and
`event_unname` functions with the actual wire headers, `DisplayEvents` and
`gpulink::run_swap`. Only device operations, ring storage and peer notification
are CPU fixtures. ASan/UBSan are enabled.

The same fixture runs the fixed baseline's real functions, not a handwritten old
algorithm. Both must pass values, wrap/padding, arm/recheck, immediate slot reuse,
valid-prefix-before-bad-record, early import signal, failed import/retry, reused
name, distinct producer targets, timeout, unname and disconnect checks. The work
control supplies 129 increasing signals in one available prefix: the old source
must fail the at-most-three-lock/broadcast bound; the candidate must pass it.
Those are operation counts, not timing or frame-rate measurements.

Four separately compiled negative controls must fail on their intended assertion:
missing partial flush, missing malformed-prefix flush, reading after consumer
publication, and missing waiter notification. Existing swap result/failure
combinations, SurfaceWrites lifecycle tests, log publication/lock controls and a
real NDK 29 ARM64 Host object build remain in the same workflow. No local builds
or tests are needed, and this workflow does not build an APK.

## Shared-device acceptance and rollback

Only `gpu-host` needs rebuilding. GPU series, library, guest bundle, kernel, wire
ABI and app remain unchanged. Use the release owner's single combined candidate;
do not replace the installed app just for this change.

On the same wallpaper, original resolution, actual 120 Hz and matched thermal
state, capture three normal pull/close pairs and three numeric `--surface-flow`
pairs. Keep full DOWN-to-UP+2 s and sustained UP+100..600 ms windows separate.
Correlate the same swap's wait object/value, Host wait-return, present sequence,
GPU copy and unique displayed image. Missing producer/GPU markers stay unresolved.
Compare first meaningful motion, distinct displayed frames, P99 and intervals
over 50 ms; also check Settings/Home, rapid reversal, old tiles/fonts and peer
disconnect/recovery. No notification content is required.

The expected mechanism is less service-thread contention when multiple display
signals arrive together, not less GPU execution. A single signal must retain the
same dependency semantics. If signals are predominantly singletons or the delay
precedes signal arrival, record that limitation rather than crediting this change.
Revert this change's normal merge commit with `git revert -m 1 -s MERGE_SHA` and
rebuild the Host; no user-data migration or GPU-series rollback is involved.
