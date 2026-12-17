# Shared surface release lookup

Source: upstream tiann/iDroid #2800, kam's
`92f29dd5b4315ddfa5022dfb4c130021859b41a2` (GPL-3.0-or-later).
The author and original DCO are retained. This is separate from #2067's
client-teardown traversal and Next's #202 per-queue write retirement.

Selector 8 receives a region block offset, but scanned the IOSurfaceID map
under `surface_lock_` for every ordinary release. An offset index now names
the stable `std::map` node. No command, device wait, shared event, pixel work,
load/store operation, wire layout or scheduling policy changes.

## Lifecycle and rollback

- Publish the index only after successful `SURFACE_PAGES` acknowledgement,
  under the existing surface mutex. In-flight and failed creations stay absent.
- Repeated asks share the original node/serial. An unowned drop still fails.
- A last-holder drop keeps the node indexed while its release is pending.
  A refused or unanswered release retains the index for reacquisition/retry.
- An accepted release forgets Next's outstanding write-list references and
  removes the offset index before erasing the map node and recycling the block.
- Client close and later unheld-block retry retain their original protocol.

Revert the source port commit to restore the linear selector 8 lookup; rebuild
only GPU Host. Guest bundle, Rust library, GPU patch series, source pins and
Host/Guest ABI are unchanged. Keep the independent regression commit when
investigating a regression, but its work-bound assertion then intentionally
fails on the old algorithm.

## GitHub-only verification

`GPU Host source QA` runs `tests/host/test_surface_offsets.py`. It extracts the
six production lifecycle methods and real `SurfaceWrites` implementation;
only the device reply, wire records and region allocator are CPU fixtures.
ASan/UBSan cover shared/duplicate holds, unowned and pending drops, refused
and interrupted creation, refused release/reacquisition, client close/retry,
ID/offset reuse and late write retirement. Exact negative controls remove
publication/erase/forget, publish before acknowledgement, or restore the old
linear lookup. They must fail at the corresponding assertion/sanitizer.

The work test performs 256 ordinary releases while another ask keeps each
node alive. A counted scalar measures table-search work without a timing or
hash-layout assumption. This is CPU algorithm coverage, not an Android speed
measurement or a notification-center frame-rate result. The same workflow
also compiles the full Android ARM64 Host object against pinned real headers
and runs existing queue/control/surface/log/perf regressions.

## Same-candidate device acceptance (pending)

Use the release owner's single candidate with the rebuilt Host; do not reset
data or change wallpaper, resolution, driver, refresh rate, or wait policies.
Use the original-quality 120 Hz wallpaper/notification-center pull-close and
Settings/Home sequence, cold first motion separate from sustained animation.
Keep input, producer, copy, Host submit, GPU start/completion and unique-display
timestamps for the same gestures, and report full-window and active-window
intervals separately. Check P99, >50 ms gaps, distinct frames, first motion,
old-image flashes and pixels, context close/reconnect and repeated switching.
Exclude capture gaps rather than calling them dropped frames. The two old
approximately 58 ms task0AUp/task1BUp windows have different terminal states
and are not an A/B pair. No device result is claimed by source/Actions checks.
