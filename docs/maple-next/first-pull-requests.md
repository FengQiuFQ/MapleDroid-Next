# First-pull request boundaries (Huygens)

This default-off diagnostic extends `--surface-flow`; it changes no wait, release,
queue limit, rendering effect, resource lifetime or image quality. It is not an FPS fix.
Build and run regressions on GitHub Actions only. Rebuild **GPU Host only**, using
the candidate's matching runtime headers/library. Guest, wire and Rust are unchanged.

The remaining question is whether one visible stall contains repeated display requests,
waiting for a producer, waiting to publish the window copy, or work already ahead of that
copy. Existing pre-v0.9 `nxtDetailA` captures lack a request's wait/release values and actual
driver-call records. The 21.780 ms median lower bound from commit return to copy GPU start
does not prove idle GPU time. The approximately 58 ms `task0AUp` and `task1BUp` windows have
different final states; keep them separate. The single-writer temporary allocation change
from upstream #2065 is already in the patch series and is not a new stall fix.

## Schema and evidence limits

Only `--surface-flow` emits these lines. It remains exclusive of verbose/content tracing.
All times are absolute `CLOCK_MONOTONIC` nanoseconds; zero means a phase was not attempted.

```text
flow-session 1 HOST_PID MONOTONIC_NS
presentflow CONTROL_SEQ TRANSACTION SURFACE SERIAL CPU_GEN
swapflow BEGIN SINCE SURFACE WAIT_PORT WAIT_VALUE RELEASE_PORT RELEASE_VALUE READY BEFORE POSTED COPY_END SIGNAL END CONTROL_SEQ RESULT
```

`READY` is the return of `display_wait`, including failure; it is not the GPU signal time.
`BEFORE` is immediately before `post_present` after taking the presentation lock.
`POSTED` is that call's return, including diagnostic formatting; neither is Vulkan submit.
`COPY_END` is the caller resuming after the copy/refusal/timeout wait, including reacquiring
the lock. `SIGNAL` precedes release posting; `END` follows it. Result is the unchanged
`SwapResult` enum (1 wait failed, 2 panel fallback, 3 held, 4 copied, 5 release posted).
`SINCE` retains the caller's original compositor marker, not an Android input timestamp.

`presentflow` also reports standalone present/hide requests. `SERIAL` is a process-local
surface-block identity, zero if unknown. Same ID, serial or CPU generation does **not**
prove equal pixels: GPU writes can change content without changing CPU generation.

`python3 gpu/perf/swap_flow.py HOST.log SAME_SESSION.trace` joins an exact unique
control sequence to `r0take` PRESENT and `r0post` IDCP. Surface identity and timestamp
bounds must agree; missing/duplicate/restarted records remain unresolved. The runtime
worker may take a request before the Host post returns. A timeout's late IDCP is not
misclassified as the caller observing a copy. Repeated complete fence tuples with the
same block and CPU generation are only **request candidates**, never permission to drop
a frame, skip a signal or bypass producer dependencies. No nearest-neighbor GPU match,
actual Vulkan submission claim, actual sampled generation or effective FPS is produced.

## Minimum shared-device capture and decision

No separate installation or data reset is requested. The release owner keeps the existing
package and data and includes the rebuilt Host in the next unified Actions candidate.
Huygens owns analysis and any follow-up fix. Device access is still on the shared schedule.

1. Keep the original wallpaper, native resolution/effects/samples, driver, brightness,
   ordinary non-root mode and measured stable 120 Hz. Record package/library SHA, thermal
   and memory state. Start from the same Home state with an empty notification list.
2. Save a normal diagnostic-off run of three pull/close pairs. Keep first-after-boot and
   warm pairs separate. Then enable only `--surface-flow` and the existing runtime
   `REIMS_VGPU_TRACE` in the same candidate; capture three identical pairs, each covering
   input through UP+2000 ms. Keep complete files from one Host process, SF and privacy-safe
   video. Runtime trace is MONOTONIC; add the existing same-process RAW/MONO bracket if
   card timestamps are also used. Never collect notification text or content logs.
3. A first movement taking >40 ms or a continuously observed visible hold >50 ms triggers
   analysis. Report the full window and eligible sustained UP+100..600 ms separately using
   `shade_windows.py`. SF updates alone do not establish changing content. Diagnose one
   same-gesture window with unique request/control/copy records; if absent, use another
   complete same-gesture window instead of splicing either old task window.
4. If wait dominates, correlate its exact event/value to the producer before touching
   composition. If publication dominates, inspect control occupancy and runtime take.
   If copy return is late, retain preceding GPU work and actual-call uncertainty. If a
   repeated tuple appears, prove sampled content and all releases before proposing a
   redundancy fix. These Host markers alone do not establish that a wallpaper job is unused.
5. Remove diagnostics, restore saved arguments, restart normally and verify Home, reverse
   gestures, wallpaper, fonts and no old-image flashes. Timing with diagnostics is not a
   speed comparison. Any eventual fix needs a diagnostic-off original-package ABBA on the
   same candidate/settings and full/sustained visible frames, P99, >50 ms and first-motion
   latency. Do not enable an unmeasured scheduling policy.

Only the marked same-session device capture remains for the request-duplication decision;
actual per-driver-call attribution would additionally need the existing optional queue-link
QA adapted to the current Rust pins. This Host-only change deliberately does not pretend
to fill that ABI. #105 remains draft until per-command publication failure/retry and late
retirement across wire-ID reuse have a proven contract.

Disable by removing `--surface-flow` and runtime trace arguments and restarting. Source
rollback is an independent revert of this change; existing #177 declarations and #202
ownership guards stay in place. No component downgrade or user-data change is required.
