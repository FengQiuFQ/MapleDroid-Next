# Read-only surface import: queue identity and remaining evidence

This candidate keeps #105's failed read-only create before device submission when a
foreign writer is still pending after 500 ms. The timeout is not a completion fence.
It does not shorten waits, retry automatically, change rendering quality or enable
#101's ordered-import experiment.

## What the Host checks

The reporting client must hold the exact live surface block and own a queue whose
creation the device accepted. The Host translates the reusable guest queue ID into
a fresh registration for this queue lifetime. Reports, read snapshots, CPU-download
snapshots, completion wakeups and cleanup use that registration. Removing a queue
retires its old report entries while retaining the surface's dirty state. Reconnecting
with the same guest queue ID does not inherit the old wait or CPU snapshot.

`queueownerstest.cpp` exercises the actual QueueOwners, SurfaceWrites and QueueWaiters:
an unfinished writer times out; after removal its snapshot is no longer running; a
replacement with the same guest ID still times out until its own completion; retry
then succeeds. A released holder and an unacknowledged queue cannot register reports.
Old CPU snapshots cannot consume the replacement's report. Reader closure remains a
separate result. Run the tests and Android Host object build in GitHub Actions only.

## What these checks do not establish

Accepting a queue create does not attest publication or the write set of an individual
command buffer. The existing SurfaceWrites / SurfaceRetire ABI names a queue ID and
sequence, without a Host-issued per-command publication token or queue-lifetime token.
The bundle remains responsible for reporting the correct commands and their retirement.
A delayed retirement delivered after reuse of a wire queue ID is not independently
distinguishable at this interface. The Host-owned registration protects already saved
snapshots; it does not make every incoming guest report authoritative.

Do not mark review 6363314870 fully resolved by ownership checks alone. In particular,
missing writer slots, an absent diagnostic flow line, a scheduled notification and elapsed
time are not proof that a reported command never published or has completed. #177's
numeric surface-flow records can correlate explicit declarations but cannot establish
actual sampling or safely authorize dropping a writer dependency.

This PR remains a draft until the per-command publication and retirement boundary has a
verified producer/Host contract and matching failed-post, queue-reuse and recovery tests.
Do not deploy the new timeout policy as a performance experiment before that decision.

## Shared-device acceptance and rollback

Use the batch's coordinated Actions-built QA package, ordinary app mode and native
resolution. Preserve the original wallpaper and all surface/commit dependencies. Record
genuine writer backlog, failed creation and retry after completion, process disconnect /
reconnect, repeated import, CPU download and release. Inspect Home and Safari redraws for
missing layers, old tiles and recovery after timeout. Measure first new visible content
and full-window tails separately from the timing of the CPU return.

Only GPU Host changes; the candidate makes no wire, guest bundle or Rust library change.
Before integration, revert the candidate commits in reverse order to restore the old Host.
If eventually merged, revert the merge independently. Do not remove synchronization or
interpret a timeout as success to recover a frame-rate number.
