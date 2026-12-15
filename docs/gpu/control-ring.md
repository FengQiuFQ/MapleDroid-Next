# GPU control submissions

On Maple `6e480a2`, a single texture create uses a validated receive packet
and a separate temporary vector before it reaches the control ring. IOSurface
grants and downloads, event messages and presents take the same extra step
from a local wire struct. Batched submissions already write directly to the
ring.

[Host::post](../../gpu/host/gpu-host.cpp) now borrows the source for the
synchronous call. The receive thread owns its packet until dispatch returns.
Stack arguments, including temporary shared-event messages, live through the
call. The [encoder](../../gpu/host/control_message.hpp) stamps the size and
sequence number on a local header and copies the payload directly to the
reserved slot. Neither waiters nor the GPU retain the borrowed pointer.
The host still checks for room and inserts wrap padding under the posting
lock, installs the reply waiter before publication and rings the doorbell
under the same conditions. This removes one allocation and one full message
copy per single post. Texture pixels and shared surface contents are separate.

## Host check

```sh
mkdir -p build/host
c++ -std=c++17 -O2 -Wall -Wextra -Werror tests/host/controlmessagetest.cpp -o build/host/controlmessagetest
build/host/controlmessagetest --bench
```

CI compares all aligned message sizes from 16 through 16,384 bytes against
the old encoding. It checks unaligned source pointers, guards, original
source bytes, sequence numbers and optional tails. The optional benchmark
uses three ABBA repetitions, 100,000 encodes per batch. Each cell shows the
median and slowest batch means in ns/message on x86-64 macOS, Apple Clang 17.

| Bytes | Staged | Direct |
| ---: | ---: | ---: |
| 24 | 42.06 / 46.51 | 3.48 / 3.98 |
| 48 | 45.12 / 48.15 | 3.74 / 4.40 |
| 128 | 45.12 / 47.58 | 4.63 / 6.07 |
| 512 | 101.96 / 109.68 | 8.19 / 10.74 |
| 4096 | 125.97 / 139.09 | 36.14 / 39.76 |
| 16384 | 280.08 / 283.05 | 116.84 / 124.23 |

## Backpressure

On Maple `9d8a3f3`, both single and batched posts sleep for 50 µs after finding
the control ring full, increasing to 1 ms after 100 retries. During each sleep
the submitter owns the shared posting mutex. Other clients cannot post, even
if the device has already freed enough space.

The [room check](../../gpu/host/control_room.hpp) now uses the existing
interrupt broadcast. A batch still publishes its prefix before ringing the
doorbell. The doorbell can raise an interrupt inline, so the poster takes the
interrupt lock only after the call returns. It checks the consumer under that
lock before sleeping and again on wake. Only enough room for the message and
its wrap padding ends the wait. The service thread still handles the interrupt
and every completion. Silent takes retain the original timed retry schedule.
A post with room takes no additional lock.

```sh
mkdir -p build/host
c++ -std=c++17 -O2 -pthread -Wall -Wextra -Werror tests/host/controlroomtest.cpp -o build/host/controlroomtest
build/host/controlroomtest --bench
```

The synthetic worker takes one 64-byte record per full post. Three ABBA
rounds of 256 full posts per batch on x86-64 macOS with Apple Clang 17
gave these median and slowest batch means in µs/post.

| Consumer | Timed sleep | Interrupt or timeout |
| --- | ---: | ---: |
| Interrupt on each take | 69.07 / 72.03 | 8.35 / 10.02 |
| Silent | 69.38 / 69.84 | 69.26 / 69.74 |

These are forced stalls. Measure how often the ring fills on Android, how
often an interrupt accompanies progress, and how long other posts wait for
the mutex. Check single and batched traffic during rapid app switches,
notification shade pulls and resume. Correlate these waits with GPU idle
intervals, frame gaps and visible results before attributing a gap to them.

## Remaining device work

The encoding benchmark excludes locks, scheduling, driver time and completion waits.
It cannot explain the long upload waits in [Maple #7](https://github.com/FengQiuFQ/MapleDroid-Next/issues/7).
[Safari tile ordering](surface-cache-alignment.md) remains in place. The
staging blit in `RgfxTexture.mm` still waits for completion in both directions.
The asynchronous upload proposed in [upstream #1356](https://github.com/tiann/iDroid/pull/1356)
needs evidence that the first consumer and any reuse remain ordered.

On the same Android device compare native-resolution builds in ABBA order.
Follow full texture IDs through upload, submission, first sample and completion
during Settings → General → Back → Home and immediate reversals. Compare total
wait across queues, first usable content, P99 and stalls above 50 ms. Check
Safari repaints, text, readback, reuse, switching and disconnect separately.
