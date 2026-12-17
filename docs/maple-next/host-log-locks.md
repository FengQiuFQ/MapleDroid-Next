# Host completion logging without holding the client lock

## Source and overlap

This ports the remaining Host changes from tiann/iDroid#2674,
`2519411e8ff6ebe83a8ae40c844f56ccecd7858c` (Baran Yilmaz). Next already
starts without `-v`, accepts explicit `gpu-host.args`, and avoids walking
posted commands just for counts on a normal boot. Do not replace that path.

tiann/iDroid#2579, `57c7546a5efc725a72d81379b371ea24c4255f9a`, is already
covered by Next #29: `ControlMessage` borrows a packet or local wire struct,
stamps only the reserved ring record, and registers the waiter or deferred
owner before publication. Next #229 additionally keeps ordinary present
completions on the service thread's stack. No part of those paths is
replaced. Next #222 changes deferred-answer collection in the runtime,
not these Host logging operations. GPU series and source pins stay intact.

## Change and regression

Normal completions no longer read the delivery clock and update diagnostic
histograms unless verbose logging was explicitly requested. With `-v`,
`--trace`, `--trace-draws` or `--surface-flow`, take owned text snapshots while
the existing client/trace locks protect their inputs, then write them after
releasing the Host client lock. Completion advancement, per-queue waiter
notifications and client wakeups retain their existing order. Explicit `rec`
timestamps and GPU timing values are captured before the later write. `say()`
adds only the existing `gpu-host:` prefix; flow declarations still join by
queue/sequence, not line arrival time. Concurrent threads' text may interleave;
sequence numbers and captured timestamps, not physical line adjacency, link it.

The completion scan uses a fixed 64 KiB text buffer, not a growing heap batch.
Only whole lines fit; oversized or excess lines are omitted with an explicit
`diagnostic log batch omitted N lines` marker after the notifications. Later
clients still advance even when an earlier queue exhausts the diagnostic budget.
Treat a marked capture as incomplete evidence, never as a missing GPU operation
or a latency improvement. Command buffers and replies are not omitted.

GPU Host source QA runs the production completion/call methods and service
tail with fixture clocks, rings and a deliberately blocked log sink. It checks
quiet completions, owned strings, trace ordering, notification-before-I/O,
long formatting, exact/oversized batch limits, later-client notification after
overflow, and unchanged waiter-before-publication. Four negative controls
re-enable quiet delivery accounting, move each sink back under the lock, or
suppress the overflow marker. The real Android ARM64 Host object and existing control-message,
backpressure, queue lifetime and surface tests run in the same workflow.
These CPU regressions are not an FPS measurement or an actual GPU run.

## Shared device acceptance and rollback

Use the shared native-resolution `21bdc999` first capture as the baseline;
do not install or build another device package for this source-only step.
At the next coordinated candidate, rebuild only GPU Host for this change.
No guest bundle, Rust library, wire ABI, shader or pixel path changes.

Compare normal-mode shade pull/close and Settings/Home, then separately run
the same gestures with explicit tracing. Preserve wallpaper, resolution,
refresh rate and thermal state. Report full DOWN-to-UP+2s and sustained
UP+100..600ms windows separately, using distinct pictures, first movement,
P99 and >50ms stalls. Correlate queue/sequence/timestamps across delayed log
writes; verify old tiles, disconnect recovery and reverse gestures. No gain
is claimed until the shared recordings support it. Revert this PR's merge
with `git revert -m 1 -s MERGE_SHA` and rebuild Host to restore the old path.
