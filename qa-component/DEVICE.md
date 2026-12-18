# iDroid #3079 — V2505A, Android ART component measurement

16 fresh ART processes in ABBA BAAB ABBA BAAB order. Input: the installed official iDroid 0.10 base APK, 4 entries totalling 2,563,564 bytes under the actual phone graphics bundle prefix. Source: [isolated measurement build](https://github.com/FengQiuFQ/MapleDroid-Next/actions/runs/50239936432) at c9d96683. [Runner](ComponentCheck.java), [A/B patch](p3079.diff), [raw numeric counters](device.json), [aggregation](summary.py).

A uses production BundleAssets.java blob 55c9a59cfecba32df58ce82ff83c022ef8308b79 (72d455fa); B uses d0f5e4aab782b69e7bc550db548eac8e1b0b8386 (iDroid #3079 head 0f2a0f30). Both are the original class, with the same separate Java measurement entry point and the Android Os.chmod callback used by GuestFiles. The workflow checked the class source IDs before creating two independent D8 archives. Neither APK nor firmware is included.

Each run used app_process under the official debuggable app's UID, its own empty private scratch directory and one production class variant. No guest session, no install, no system tuning. Each process executed three consecutive individual calls, in order:

1. **fresh:** copy into an empty temporary tree and generate its fingerprint stamp.
2. **compare:** remove only this test stamp and re-run with identical target contents. This exercises the full file comparison, not a real APK update.
3. **hit:** repeat with stamp in place (negative control; streaming buffers not used).

After each three-call sequence verify count, lengths and ZIP CRC32 of every output against the official APK. 16/16 passed. The test tree was removed; the official APK hash was unchanged. Thermal status 0 before all runs; whole-device memory PSI full avg10 range 0.01–0.18%. No isolated process or heap peak can be inferred from these counters.

## Medians (8 A / 8 B)

| Phase | ART allocation (KiB) A → B | Thread CPU (ms) A → B | Elapsed (ms) A → B |
|---|---:|---:|---:|
| fresh | 3260 → 792 | 18.949 → 18.840 | 19.118 → 19.027 |
| compare | 5164 → 220 | 12.904 → 11.494 | 13.156 → 11.548 |
| hit | 52.05 → 44.03 | 0.289 → 0.219 | 0.287 → 0.218 |

Each row of raw phase counters is [entry count, current thread CPU ns, elapsed ns, ART bytes allocated delta, ART GC count delta]. The last two use Debug.getRuntimeStat, which counts the process, not just the comparing thread. Each adjacent pair has opposite arms. Compare allocated less in 8/8 pairs, elapsed and CPU were lower in 7/8. No GC was counted. The hit path is short and shares no streaming work; do not attribute its delta to this change. No claim of lower RSS, fewer collections, or a boot-time change. A changed same-length entry may incur a second ZIP read and was not timed. Run summary.py with Python 3 against the adjacent data file to reproduce the medians.
