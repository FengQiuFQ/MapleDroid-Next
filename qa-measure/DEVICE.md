# Single-change device measurements: shared table residency

[Build](https://github.com/FengQiuFQ/MapleDroid-Next/actions/runs/50225672161) · [raw counters](device-pages.csv) · [probe](residency.inc) · [source verification](ranges.py) · [manifest](manifest.json).

All ten boots use the same initialized official iDroid 0.10 installation on a vivo V2505A (arm64, API 37, 4 KiB host pages), system driver, GPU host and guest. 1170×2574 @3, refresh request 120 Hz. The app-UID development entry runs the verified kernel in its own scratch directory. Each trial starts a fresh kernel, shared memfd and host. No APK replacement, no dropping system caches. These are process restarts, not clean installs.

The common diagnostic kernel A is based on tiann/iDroid `72d455fa2989066a81b62ea94349eeaeaab1c8dd`. The two independent treatments are [#3019](p3019.diff) in proc.cpp and [#3059](p3059.diff) in ipc.cpp. Neither includes the other. The workflow applied each production delta to the base, added the same observation code to all builds, and reversed the delta to check that all four instrumented source blobs matched the instrumented control before reapplying it. Build head `321804cf6d43dc6ab80665d5dfc7a6b88b6f9e43`. The data-only commit is not the build head.

## Reading the CSV

- The existing PID 1 pressure poll samples at most once per second. mincore bit 0 counts currently resident **whole host pages strictly within each array**. We count the shared object once, not per process, and exclude partial boundary pages. The shared header and a far untouched tail page are positive and negative controls (1 and 0 in all samples). The counter does not read any payload. No guest or account data is included.
- The CSV includes all samples, not just the steady window. Time is relative to the new guest home-ready marker; negative times are during boot. Take the median of samples between +4000 and +8000 ms **within a trial**, then compare the trial values. Each boot is one observation. Thermal status is sampled before launch, at Home, and at the end. Kernel process counts are a snapshot after Home, not the process-table high water mark.
- The scan records wall time, including scheduling. Individual scans reached 192.843 ms under pressure, and the shorter reverse table costs less to scan. Do not use these trials as evidence for boot time, frame rate or CPU speed. Residency is not a count of swapped pages, total physical memory saved, allocation size, or whole-app PSS. No claim about other workloads or devices.

| Trial | Kernel | Thermal | Kernel processes | Process table pages | Reverse table pages |
|---|---|---|---:|---:|---:|
| aa1 | A | 0/0/1 | 163 | 590 | 1753 |
| dd1 | #3059 | 1/1/1 | 145 | 581 | 1242 |
| dd2 | #3059 | 2/2/2 | 147 | 582 | 1236 |
| aa2 | A | 2/2/2 | 147 | 582 | 2120 |
| aa3 | A | 2/2/2 | 145 | 581 | 2079 |
| cc1 | #3019 | 2/2/2 | 145 | 215 | 2128 |
| cc2 | #3019 | 2/2/2 | 145 | 215 | 2054 |
| aa4 | A | 2/2/2 | 145 | 581 | 2064 |
| dd3 | #3059 | 2/2/2 | 145 | 581 | 1324 |
| aa5 | A | 2/2/2 | 145 | 581 | 2070 |

**#3019:** A/C/C/A, each pair differs by 366 pages (1464 KiB). Same capacity: 757 full pages. The earlier whole-arena observation was inconclusive, so this test isolates the process array.

**#3059:** A/D/D/A then an additional D/A pair after the separate #3019 block. The opening pair is unmatched (different thermal status and process counts). The two matched pairs show 884 and 746 fewer resident pages respectively (3536 and 2984 KiB). Both matched pairs are D then A; cache or order effects are not excluded. Full pages in the range: 32767 on A, 16383 on D; the difference in requested address space is not the observed resident difference.
