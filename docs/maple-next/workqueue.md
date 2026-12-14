# Pending workqueue admission

At `6e480a2`, [park_until_request](../../kernel/threads.cpp) scans up to
1,024 requests and shifts the tail after removal while holding the workqueue
lock. This happens only when requests have queued behind the constrained
limit (64) or the worker limit (512). Worker identity, port reminting and
wakeups are unchanged.

The [pending queue](../../kernel/workqueue_pending.h) keeps the oldest request
inline. Two rings behind it separate constrained work from requests allowed
to bypass that limit. Each unrestricted entry records the constrained tail
when it arrives. Once the constrained head reaches that position the entry
precedes all remaining constrained work in the rings. A full constrained
pool can still take the oldest unrestricted request immediately. Counters
wrap at 65,536, well beyond the shared capacity. The arm64 queue occupies
34,848 bytes of zero-initialized static storage, up from 16,384 bytes plus
a count. Empty and single-request queues never touch either array.

## Reproduction

```sh
mkdir -p build/host
c++ -std=c++17 -O2 -Wall -Wextra -Werror tests/host/workqueue_pending.cpp -o build/host/workqueue_pending
build/host/workqueue_pending --bench
```

CI checks admission order against the old algorithm with full queues, 140,000
mixed enqueue/dequeue pairs spanning counter wrap, 500,000 seeded operations
and resets. The optional benchmark reports ns per enqueue/dequeue pair.
FIFO removes the oldest item. Bypass takes an event behind constrained work
when no constrained slot is available. Depth is the peak pending count.

On x86-64 macOS, Apple Clang 17, each cell shows the median / slowest of
six batch means (three ABBA repetitions, 100,000 pairs per batch).

| Operation | Depth | Linear (ns) | Rings (ns) |
| --- | ---: | ---: | ---: |
| FIFO | 1 | 2.08 / 2.24 | 2.05 / 2.08 |
| FIFO | 2 | 5.71 / 5.85 | 5.36 / 5.36 |
| FIFO | 4 | 5.61 / 5.62 | 2.06 / 2.13 |
| FIFO | 64 | 35.56 / 42.09 | 2.41 / 2.51 |
| FIFO | 256 | 123.55 / 125.71 | 2.59 / 20.51 |
| FIFO | 1024 | 477.68 / 482.24 | 2.60 / 2.78 |
| Bypass | 1 | 2.39 / 5.32 | 1.78 / 1.78 |
| Bypass | 64 | 33.17 / 35.04 | 2.08 / 2.10 |
| Bypass | 1024 | 397.79 / 398.89 | 2.06 / 2.34 |

This isolates queue bookkeeping. It excludes locking, scheduling and guest
execution. The [shade traces](README.md#notification-shade) do not establish
how often this queue fills. On a 120 Hz device, compare matched non-root
builds in ABBA order at native resolution, holding wallpaper and thermal
state fixed. Correlate pending depth and wake-to-run latency with the first
GPU submission and unique frames. Report P99 intervals, stalls above 50 ms,
input latency and image correctness separately.
