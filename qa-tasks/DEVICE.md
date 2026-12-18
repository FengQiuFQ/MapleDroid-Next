# Task and notification-ring residency, and fork-child CLOEXEC_DEFAULT CPU

[GitHub Android build](https://github.com/FengQiuFQ/MapleDroid-Next/actions/runs/50236636390) · [Source and build checks](measure.py) · [Page probe](residency.inc) · [Manifest](manifest.json) · [Page counters](tables.csv) · [Spawn counters](spawn.csv) · [Per-boot summaries](results.json)

One vivo V2505A, Android API 37, 4 KiB host pages. Ten independent kernel restarts in the same initialized official iDroid 0.10 environment, using its app-UID development entry, the same installed host, system GPU driver, 1170×2574 @3 and 120 Hz request. Each boot starts a fresh kernel, host, scratch directory and shared arena. No APK replacement, root, system cache flush or extra workload. Caches evolve across the sequence.

Build commit `7ec2cdffe7f1d5e834892b30c7ddb611ba13fa16` applies each production delta separately to `72d455fa2989066a81b62ea94349eeaeaab1c8dd`, checks the original and patched Git blob IDs and reverse application, then adds identical observation code. A is the observation control. B = A + [#3034](p3034.diff), C = A + [#3112](p3112.diff), D = A + [#3161](p3161.diff). No stacking. Changed production lines match the original PRs (see original-*.json); not a test of the entire original branch or later main. Four distinct kernel hashes checked before use. Adjacent ABBA blocks share a control boot. All thermal status checkpoints before, at Home and at the end were 2. PSI is system memory full avg10 (%) at these checkpoints.

|Boot|Kernel|Processes|PSI|Proc pages|Task + ring pages|Sweeps used/all|CPU p50 µs|CPU p90 µs|CPU sum ms|Wall p50 µs|
|---|---|---:|---|---:|---:|---:|---:|---:|---:|---:|
|ta1|A|159|0.12/28.96/34.89|587|166|160/180|788.047|1786.197|161.454|1141.875|
|tb1|3034|143|2.15/16.6/11.11|580|147|153/164|798.127|1010.26|133.92|1002.136|
|tb2|3034|146|2.52/15.91/13.14|581|148|154/166|774.843|1150.573|129.793|1056.978|
|ta2|A|145|2.76/13.03/10.88|581|153|154/166|779.87|1048.906|130.75|927.5|
|tc1|3112|145|2.42/14.01/11.16|581|153|153/166|437.917|630.364|75.694|587.343|
|tc2|3112|145|2.85/11.87/7.61|581|153|153/166|428.854|578.073|76.061|481.875|
|ta3|A|145|2.18/14.82/12.36|581|153|154/166|762.526|840.261|121.342|857.135|
|td1|3161|145|1.07/14.32/11.55|581|153|153/166|695.573|991.509|119.183|804.635|
|td2|3161|145|2.01/13.07/10.43|581|153|153/166|703.437|1201.928|124.401|781.407|
|ta4|A|145|2.12/12.09/10.6|581|153|152/166|779.947|1136.459|133.463|1084.454|

## Reading the counters

* IPC: mincore bit 0 counts resident complete pages within one shared extent, starting at Ipc::tasks and ending at the end of Ipc. This includes the ring payloads in both layouts, even when separated. 541 pages in both arms, 757 pages in the unchanged proc control. The populated header and untouched tail controls read 1/0. Take a per-boot median in the +4 to +8 second window relative to the fresh Home marker. The first control had more processes and different pressure. The smaller later difference alone does not justify claiming a user-visible memory saving. These counts are not PSS.
* Spawn: for a fork child with CLOEXEC_DEFAULT (not SETEXEC), read CLOCK_THREAD_CPUTIME_ID around the entire close loop after file actions, including the snapshot in D. CLOCK_MONOTONIC surrounds the CPU interval. Count eligible slots and log only after both clocks stop. The separate samples cover 1,020 eligible numbers, not 1,020 open descriptors. Select valid clocks from launch through the Home marker, by end timestamp. Negative relative times precede Home. The CSV also retains later sweeps, marked excluded. Per restart, use the median, nearest-rank p90, and sum of thread CPU across these sweeps. Calls are not independent boots. Sums across children are not serial wall time saved.
* Process counts are snapshots after Home. CPU placement and memory pressure were not fixed. Check both directions of each comparison. The observation code has cost and the device is one model; these numbers are for the measured paths, not a boot-time, FPS, energy or end-to-end latency claim. No names, paths, descriptors, page contents or guest logs are part of these samples.
