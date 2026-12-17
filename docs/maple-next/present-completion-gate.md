# Ordinary GPU completion fast gate

## Boundary

The GPU host receives ordinary `RGFX_EVT_COMPLETE` replies and display-present
replies on the same completion ring. `Host::present_answered()` updates the
display's `presents_` map and wakes a matching present waiter, while ordinary
completion replies have no display state to update.

At the source baseline, every ordinary completion enters `present_lock_` before
finding that its sequence is absent from `presents_`. During notification-center
and Settings rendering this makes unrelated client work contend with the lock
that protects the display's outstanding present map.

The host now publishes the lowest and highest outstanding present sequence in
two sequentially consistent atomics. A completion outside that conservative
interval returns before taking `present_lock_`. A sequence inside the interval
still takes the original lock and performs the authoritative map lookup, so an
interleaved hole is safe. While a new present is being posted, the `present_posting_`
flag keeps the original lock path for the publication race: the reply can arrive
before its map entry is inserted, and waits until the entry is visible. After
the map update, the interval is republished before the flag is cleared.

Only the service thread calls `present_answered` and removes map entries. It
also runs the fast gate, so it cannot concurrently observe a shrinking interval.
Posters hold `present_lock_` and only add increasing control seqnos: they either
extend the old interval or publish the first entry. The posting flag is set
before the release/SC ring publication and cleared after the bounds are stored;
an observed reply is causally after its own publication. The ring's existing
acquire/SC loads and stores remain unchanged. Keep these single-consumer and
publication properties if the completion service is ever parallelized.

This removes only a negative map lookup and mutex acquisition for completions
that are provably outside the outstanding present interval. It does not alter
the control-ring order, Vulkan/Metal work, shared events, wait deadlines,
present/release ordering, refused surfaces, old-content protection, or resource
lifetime. It adds no priority or timer policy.

## Actions regression

`tests/host/test_present_completion.py` extracts the production
`post_present`, range publication, and `present_answered` methods. With the
pinned GPU wire headers and ASan/UBSan it checks:

- ordinary completion skips `present_lock_` when no outstanding present can
  have that sequence;
- the same 4,096-completion fixture compares the pinned baseline's real methods
  with the candidate, counting mutex acquisitions separately from time;
- an in-flight reply racing publication waits for the original lock and finds
  the map entry after it is indexed;
- an interval hole remains conservative and uses the authoritative map;
- refused presents still wake their own copy waiter and republish the range;
- late refusals do not clear a newer surface's block, and a successful COMPLETE
  does not replace the separate IDCP draw notice;
- hide, duplicate replies, timed-out copy waiters and reused surface IDs retain
  their sequence-specific behavior;
- four source mutations fail at precise assertions: the missing fast gate,
  posting guard, insertion publication and retirement publication.

The same GPU Host workflow retains the display signal batch, real `run_swap`,
failure, disconnect, lifecycle and NDK ARM64 object regressions. This is an
operation-count regression, not a frame-rate measurement. A real display run
must correlate per-command completion seqno with the unique present seqno before
crediting a visible benefit.

## Deployment and rollback

Only `gpu-host` needs rebuilding. Use the release owner's combined candidate;
do not install a standalone package. On the same wallpaper, resolution, panel
rate and thermal state, compare normal and numeric notification-center pull/
close plus Settings/Home. Keep complete and sustained windows separate and
check first meaningful motion, distinct frames, P99, >50 ms gaps, old tiles,
rapid reversal and disconnect recovery.

The normal rollback is `git revert -m 1 -s MERGE_SHA` for this PR's merge and a
Host rebuild. No guest, GPU series, kernel, wire ABI or user-data migration is
needed.
