# SPDX-License-Identifier: GPL-3.0-or-later
"""One uncut REIMS_VGPU_TRACE per process. Only export numerical pool and job records."""
import json
import sys
from collections import defaultdict
from pathlib import Path

TAGS = 'vrmake vralloc vrshort vridle vrhit vrout vrfree'.split()
UNIT, LONG = 16 << 20, 24_248_320


def decode(lines):
    rows, jobs, starts, ends = [], defaultdict(list), defaultdict(list), defaultdict(list)
    for n, line in enumerate(lines, 1):
        f = line.split()
        if len(f) < 3:
            continue
        if f[2] in TAGS:
            nums = f[:2] + f[3:]
            if len(nums) != 9 or not line.endswith('\n') or not all(
                v.isascii() and v.isdecimal() and len(v) <= 20 and int(v) < 2**64 for v in nums
            ):
                raise ValueError(f'invalid pool row {n}')
            t, thread, seq, pool, aid, size, a, b, c = map(int, nums)
            if min(t, thread, seq, pool, aid) == 0 or size not in (UNIT, LONG):
                raise ValueError(f'invalid stamp or identity {n}')
            rows.append((t, seq, pool, aid, size, f[2], thread, a, b, c))
        elif len(f) >= 5 and f[2:4] == ['r0job', '519']:
            starts[int(f[4])].append((int(f[0]), int(f[1])))
        elif len(f) >= 4 and f[2] == 'r0jobdone':
            ends[int(f[3])].append((int(f[0]), int(f[1])))
    if not rows:
        raise ValueError('no lifetime evidence')
    if sorted(r[1] for r in rows) != list(range(1, len(rows)+1)):
        raise ValueError('sequence gap or multiple processes')
    for job, start in starts.items():
        if len(start) == len(ends[job]) == 1:
            first, worker = start[0]
            last, end_worker = ends[job][0]
            if worker == end_worker and first <= last:
                jobs[worker].append((first, last, job))

    idle, removed, origin, sizes = {}, {}, {}, {}
    retired = set()
    freed = defaultdict(list)
    for t, _, pool, aid, size, tag, _, duration, _, _ in rows:
        if tag == 'vrfree':
            freed[pool, size].append((t, t + duration, aid))
    out = []
    for t, seq, pool, aid, size, tag, worker, a, b, c in sorted(rows):
        key = pool, aid
        if sizes.setdefault(key, size) != size:
            raise ValueError('allocation length changed')
        row = dict(ns=t, pool=pool, allocation=aid, size=size, event=tag)
        if tag == 'vridle':
            if key in idle or c == 0 or b > 1:
                raise ValueError('invalid idle epoch')
            idle[key] = t, b
            row.update(events=a, retiring=b, last_block=c)
        elif tag in ('vrhit', 'vrout'):
            epoch = idle.pop(key, None)
            if epoch and (epoch[0] != a or (tag == 'vrhit' and epoch[1])):
                raise ValueError('stale or retired epoch')
            row.update(idle_ns=t-a if epoch else None)
            if tag == 'vrhit':
                row.update(request_bytes=b, block=c)
            else:
                if c > 4:
                    raise ValueError('unknown retirement cause')
                row.update(events=b, cause=c)
                removed[key] = t
        elif tag == 'vrfree':
            if not b <= t:
                raise ValueError('free clock')
            start = removed.pop(key, None)
            row.update(pacing_ns=t-b, driver_ns=a, out_to_free_ns=t-start if start else None)
            if start is not None:
                retired.add(key)
        elif tag == 'vrmake':
            if key in origin or a > 2:
                raise ValueError('invalid make')
            origin[key] = a, t
            row.update(source=a)
            # Same-size predecessors are context, never a reuse identity.
            prior = [(end, old) for _, end, old in freed[pool, size]
                     if end < t and old != aid and (pool, old) in retired]
            if prior:
                end, old = max(prior)
                row.update(prior_free_gap_ns=t-end, prior_id=old)
        elif tag == 'vrshort':
            if not t <= a <= b or c > 1:
                raise ValueError('pressure clock')
            row.update(cleanup_ns=a-t, wait_ns=b-a, retry=c)
        elif tag == 'vralloc':
            if c > 3:
                raise ValueError('driver flags')
            source, start = origin.get(key, (None, None))
            # Intersect the actual driver spans, not the time spent pacing or
            # waiting for a retry. Concurrent frees can overlap one another.
            overlap = sorted((max(t, begin), min(t+a, end))
                             for begin, end, old in freed[pool, size]
                             if old != aid and begin < t+a and end > t)
            covered, cursor = 0, t
            for begin, end in overlap:
                covered += max(0, end - max(begin, cursor))
                cursor = max(cursor, end)
            matches = [j for l, h, j in jobs[worker] if l <= t <= t+a <= h]
            row.update(driver_ns=a, bytes=b, failed=c & 1, spill=c >> 1, source=source,
                       since_make_ns=t-start if start is not None else None,
                       same_size_free_overlap_ns=covered,
                       job=matches[0] if source == 1 and len(matches) == 1 else None)
        out.append(row)
    return dict(records=out, unpaired_idle=len(idle), unpaired_removal=len(removed))


if __name__ == '__main__':
    with Path(sys.argv[1]).open(encoding='utf-8') as f:
        print(json.dumps(decode(f), indent=2))
