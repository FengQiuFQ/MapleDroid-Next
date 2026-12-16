# Surface reports: ownership and the remaining publication boundary

This change separates the Host-only ownership and snapshot-lifetime part of draft #105.
It retains the existing read-import wait loop, deadline, timeout result, surface/commit
dependencies, CPU write-back and resource release ordering. It is not a frame-rate claim
and does not enable #101 or a scheduling policy.

## Independently enforced

Only a live holder of the exact surface block may report writes, and only after the
device acknowledged its own queue creation. The Host assigns a fresh registration to
each queue watch across clients. Read snapshots, completion wakes, CPU downloads and
cleanup use that registration instead of the reusable wire ID. Rejected creation removes
only its own registration. Queue/block teardown retires orphaned bookkeeping while
retaining the dirty flag. An old CPU download cannot clear a replacement's write.

`queueownerstest.cpp` uses the actual QueueOwners and SurfaceWrites helpers to exercise
failed/repeated creation, held/released/making blocks, disconnect/replacement, old CPU
snapshots and completion/retry. `test_surface_ownership.py` removes each real grant or
acknowledgement guard in an isolated copy and requires failure at the matching assertion,
after successful compilation. GitHub Actions runs those controls, the related writer and
waiter tests, and the full Android Host object build.

## ABI evidence and limits (draft #105 remains blocked)

The locked reims-vgpu source is `35ae0d81e4ed4563c852cbee201f7913cca32817` plus
this repository's patch series. The relevant public source locations are:

- `guest/bundle/src/RgfxCommandObjects.mm`: `rgfxPost` names accesses only after a
  successful encoder finish; a held buffer names them at scheduling. A refused/unposted
  command follows the failure path. Completion can race the post's naming.
- `guest/bundle/src/RgfxMetalDevice.mm`: `rgfxKextSurfaceWrites` sends queue, sequence,
  count and block/surface pairs in a separate IOKit call. `rgfxKextSurfaceRetire` sends
  only queue and sequence. Neither payload contains a queue-lifetime token or Host-issued
  publication receipt. A write-report refusal is logged; it does not retract GPU work.
- `guest/bundle/src/RgfxCommandObjects.mm`: `rgfxHostDone` and
  `rgfxWriteBackAndRetire` retire in-place or copied writes after their respective
  completion/write-back boundary. A scheduled notification alone is not completion.
- `guest/bundle/src/RgfxRegion.hpp`: SurfaceWritesFn and SurfaceRetireFn have no lifetime
  argument or publication acknowledgement result. The failed-post commit-order repair
  from #96 remains in the patch series; it does not add either surface-report token.

The test's `publication_boundary` deliberately reproduces both unresolved cases with
the real helpers: an owned/acknowledged queue can report an otherwise unposted sequence,
and a late `(wire queue, through)` retirement cannot identify an older queue lifetime
after the same wire ID is reused. Saved Host snapshots are protected; the incoming
legacy wire report is not a per-command publication proof. Do not mark #105's stronger
fail-closed import policy as ready from these ownership tests.

A complete solution needs a producer/Host contract for an actually published command
and its write set, plus a generation on reports/retirement. It must preserve held-buffer
scheduling, finish failure, completion-before-naming, CPU-copy write-back, disconnect and
old-bundle compatibility. Absence from a diagnostic scan is not a failed-post receipt.

## Coordinated package and rollback

Rebuild GPU Host only through Actions with the package's matching headers. No guest
bundle, Rust library, wire ABI or patch-series change is made here. Keep the current
candidate and data; do not install a second package for this check.

In the shared device window, capture normal native-resolution shade pull/close and
Settings/Home with the same wallpaper, panel/guest rates and thermal state. Include
process disconnect/recovery, CPU surface locks and Home/Safari redraws. Verify no stale
tiles or missing layers. Use `shade-acceptance.md` for first meaningful movement and
complete/sustained visible-content windows. This CPU lifecycle fix does not establish
a device performance improvement. Roll back by reverting this PR's merge independently;
never remove a wait, release or old-image dependency as a workaround.
