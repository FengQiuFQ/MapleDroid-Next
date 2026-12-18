# What stays private after fork: two table resets, one watcher control

[Build and ARM64 checks](https://github.com/FengQiuFQ/MapleDroid-Next/actions/runs/50229333081) · [Per-boot data](table-pages.csv) · [Joint distribution, per process](table-histogram.csv) · [Read-only sampling functions](collector.py) · [Kernel hashes and table geometry](fingerprints.json).

Ten complete restarts on a vivo V2505A, Android API 37, 4 KiB host pages. One preceding control attempt yielded no usable thread count and was stopped. The same corrected collector is used for all ten complete boots. The runs use the app UID's development path, the same initialized official iDroid 0.10 guest, same system driver and GPU host, 1170x2574 @3 and a 120 Hz request. No APK replacement, system cache drops or other guest activity requested. The kernel, host and scratch directory were restarted for each observation; the installed data and evolving caches were retained.

A = tiann/iDroid `72d455fa2989066a81b62ea94349eeaeaab1c8dd`. Each other letter adds only its own production patch (linked below). These are uninstrumented kernels from QA commit `bfcb1d08332014663330674f0c1186a6f8d06304`, not builds of a later main or runs of the QA fixtures. Hashes checked on transfer and again before launch.

## Sampling

- At about 4, 6, 8 s after observing the new Home marker, sum Threads for that app UID's libikernel.so processes. Counts are snapshots, not a way to identify specific threads. The collector then visits processes serially. The CSV includes all windows in milliseconds relative to the device's fresh Home marker. No repeated samples are treated as independent boots.
- Only inspect pagemap flags in complete pages within each measured symbol of the running, fixed-address executable. Require matching executable and a stable start time either side of the process sample. Count only complete reads of all three ranges. No page contents or PFNs used. The ELF symbol boundaries are from the CI artifact for each variant, not guessed from one binary. On these builds the same 15, 2 and 1 complete pages per process fit inside g_mutex_grants, bsd_aio's g_entries and g_live respectively. No rwqueue pages sampled.
- For each range, report counts of virtual page mappings: present (bit 63), present **and** flagged exclusively mapped (bits 63 and 56), nonpresent swapped (bit 62), and file/shared-anonymous present (bit 61, zero throughout). The remaining lookups are neither present nor swapped. A non-exclusive page may be shared or a zero page. An exclusive flag is not an allocation trace; a large folio can also affect its semantics. Do not treat mappings as distinct physical pages or add swapped and resident counts into a physical saving. This is not a measurement of PSS, compressed memory, CPU time, launch latency or FPS.
- The sampling pass itself takes seconds. Memory pressure varies (Home PSI full avg10 reported); processes can appear and disappear between snapshots. Each boot contributes one sweep. Adjacent A/B blocks share an endpoint control, not extra independent controls. All observations included in the CSV.

## [#3026: AIO](../qa-dirac/3026/production.diff)

A–C–C–A. All thermal samples 2. Columns are for the two complete interior pages only.

| Trial | Stable processes | Present | Of which exclusive | Swapped |
|---|---:|---:|---:|---:|
| a2 | 145 | 207 | 205 | 83 |
| c1 | 147 | 292 | 0 | 0 |
| c2 | 145 | 288 | 0 | 0 |
| a3 | 145 | 214 | 212 | 76 |

The candidate has **more** present mappings, but none marked exclusive and none swapped. This is consistent with reading zero pages rather than writing each child's copy. The unchanged mutex table still has 1,049 and 1,231 exclusive resident mappings on the two C runs. The counts measure the entire #3026 delta, not the separate contribution of either reset pass.

## [#3023: fork reset](../qa-dirac/3023/production.diff)

A–D–D–A. All thermal samples 2. The mutex columns cover the 15 complete interior pages only, not the full reset.

| Trial | Stable processes | Mutex present | Of which exclusive | Mutex swapped | Live exclusive | AIO exclusive (unchanged) |
|---|---:|---:|---:|---:|---:|---:|
| a3 | 145 | 1,277 | 1,277 | 883 | 128 | 212 |
| d1 | 146 | 2,150 | 78 | 25 | 2 | 204 |
| d2 | 145 | 2,151 | 79 | 9 | 1 | 213 |
| a4 | 145 | 1,136 | 1,135 | 1,024 | 128 | 202 |

The reduction is specific to the modified tables. The counts above do not isolate the mutex change from the live-table change within the same patch. In-place exec still takes the unconditional reset path.

## [#3160: watcher](../qa-dirac/3160/production.diff)

A–B–B–A. The first control has different pressure, thermal status and process count. The other control has 2,037 threads at the last snapshot for 145 processes versus 2,068 / 145 and 2,013 / 143. This does not establish a reduction in thread count. No performance claim or request for reconsideration based on this comparison.
