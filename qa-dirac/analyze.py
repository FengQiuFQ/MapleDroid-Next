# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarize captured anonymous numeric records; never infer a benefit from missing values."""
from pathlib import Path
import argparse,collections,json,statistics

def totals(frame):
    p=frame['parsed'];processes=p['processes']
    if not p['complete'] or p['errors'] or not processes or any('stat' not in v for v in processes):return None
    row=dict(processes=len(processes),threads=sum(v['stat']['threads'] for v in processes))
    for field in ['Pss','Private_Dirty','SwapPss']:
        if all(field in v.get('memory_kib',{}) for v in processes):row[field+'_kib']=sum(v['memory_kib'][field] for v in processes)
    row['per_process']=[dict(pid=v['pid'],starttime=v['stat']['starttime'],comm=v['stat']['comm'],threads=v['stat']['threads'],thread_detail_complete=len(v['threads'])==v['stat']['threads'],memory_kib=v.get('memory_kib',{})) for v in processes]
    return row

def summarize(record):
    frames=[totals(f) for f in record['frames']];valid=[f for f in frames if f is not None];out=dict(variant=record['variant'],phase=record['phase'],kernel=record['kernel'],complete=record['complete'],frames=len(frames),valid_frames=len(valid),error=record.get('error'),per_frame=valid,notes=['Whole-UID guest PSS totals are not per-table residency.','PSS is not multiplied by the process count.','Global PSI avg10 is not application-exclusive stall time.','Thread counts alone do not identify a specific helper; compare matched guest process rosters.'])
    for key in ['processes','threads','Pss_kib','Private_Dirty_kib','SwapPss_kib']:
        values=[f[key] for f in valid if key in f]
        out[key]=dict(samples=len(values),median=statistics.median(values) if values else None,min=min(values) if values else None,max=max(values) if values else None)
    # Only surviving same-starttime processes can have meaningful CPU/fault deltas.
    changes=[]
    for left,right in zip(record['frames'],record['frames'][1:]):
        a={(v['pid'],v['stat']['starttime']):v['stat'] for v in left['parsed']['processes'] if 'stat' in v}
        b={(v['pid'],v['stat']['starttime']):v['stat'] for v in right['parsed']['processes'] if 'stat' in v}
        if not left['parsed']['complete'] or not right['parsed']['complete']:continue
        deltas={k:sum(b[i][k]-a[i][k] for i in a.keys()&b.keys()) for k in ['utime','stime','minflt','majflt']}
        deltas.update(matched_processes=len(a.keys()&b.keys()),new_processes=len(b.keys()-a.keys()),exited_processes=len(a.keys()-b.keys()),request_interval_ns=right['request_monotonic_ns']-left['request_monotonic_ns'])
        changes.append(deltas)
    out['survivor_deltas']=changes
    return out

def main():
    p=argparse.ArgumentParser();p.add_argument('files',nargs='+');p.add_argument('--output',required=True);a=p.parse_args()
    rows=[]
    for name in a.files:
        r=json.loads(Path(name).read_bytes());s=summarize(r);s['source']=name;rows.append(s)
    Path(a.output).write_text(json.dumps(rows,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    for r in rows:print(r['source'],r['variant'],'complete',r['complete'],'processes',r['processes']['median'],'threads',r['threads']['median'],'PSS',r['Pss_kib']['median'],'Private_Dirty',r['Private_Dirty_kib']['median'])
if __name__=='__main__':main()
