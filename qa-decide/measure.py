# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline validation/summary of numeric-only natural #3038 observations. Never calls ADB."""
from pathlib import Path
import argparse,hashlib,json,re,statistics
BASE='72d455fa2989066a81b62ea94349eeaeaab1c8dd'
FIELDS={'schema','pid','tid','hit','words','guest_pages','host_page','full_bytes','span_bytes','full_host_pages','span_host_pages','geometry_ok','begin_ns','end_ns','cpu_ns','wall_ns','minflt','majflt'}
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def row(line):
    if not line.startswith('qa.wordspan '):raise ValueError('numeric-only probe log required')
    chunks=line[len('qa.wordspan '):].split();values={}
    for chunk in chunks:
        m=re.fullmatch(r'([a-z_]+)=(-?\d+)',chunk)
        if not m or m[1] in values:raise ValueError('malformed or duplicate field')
        values[m[1]]=int(m[2])
    if set(values)!=FIELDS or values['schema']!=1:raise ValueError('unexpected schema')
    if values['pid']<=0 or values['tid']<=0 or values['hit'] not in [0,1]:raise ValueError('invalid process or hit')
    if not values['hit']:
        if any(values[k] for k in ['words','guest_pages','full_bytes','span_bytes','full_host_pages','span_host_pages']):raise ValueError('nonempty miss')
        if any(values[k]!=-1 for k in ['begin_ns','end_ns','cpu_ns','wall_ns','minflt','majflt']):raise ValueError('miss must not invent timings')
        return values
    host=values['host_page'];pages=values['guest_pages'];span=values['span_bytes']
    if host<=0 or 16384%host or values['geometry_ok']!=1 or not 0<pages<=values['words']:raise ValueError('invalid geometry')
    if values['full_bytes']!=pages*16384 or not pages*4<=span<=values['full_bytes']:raise ValueError('invalid byte span')
    if values['full_host_pages']!=values['full_bytes']//host or not pages<=values['span_host_pages']<=values['full_host_pages']:raise ValueError('invalid nominal pages')
    for name in ['begin_ns','end_ns','cpu_ns','wall_ns','minflt','majflt']:
        if values[name]<-1:raise ValueError('invalid unknown sentinel')
    if values['begin_ns']>=0 and values['end_ns']>=0:
        if values['end_ns']<values['begin_ns'] or values['wall_ns']!=values['end_ns']-values['begin_ns']:raise ValueError('inconsistent clock interval')
    return values

def validate(manifest,receipt,log_bytes):
    if manifest['base']!=BASE or receipt['base']!=BASE:raise ValueError('wrong frozen base')
    if manifest.get('same_observation') is not True or manifest.get('probe')!='IDROID_QA_WORDSPAN=1':raise ValueError('matching observation required')
    if receipt.get('host_page_size') not in [4096,16384]:raise ValueError('supported host page size required')
    arm=receipt['variant']
    if arm not in ['A','B'] or arm not in manifest['results']:raise ValueError('wrong arm')
    want=manifest['results'][arm]['kernel']
    if receipt['kernel_sha256']!=want or receipt['qa']!=manifest['qa']:raise ValueError('kernel or QA mismatch')
    if receipt['log_sha256']!=hashlib.sha256(log_bytes).hexdigest():raise ValueError('log hash mismatch')
    if receipt.get('probe_enabled') is not True or receipt.get('complete') is not True:raise ValueError('disabled or incomplete capture')
    exe=receipt['verified_executable']
    if exe.get('sha256')!=want or not re.fullmatch(r'/data/(?:user/0|data)/dev\.idroid\.panel/files/dev/[A-Za-z0-9_./-]+/libikernel\.so',exe.get('path','')) or '..' in exe['path'].split('/'):
        raise ValueError('verified executable receipt required')
    before,after=receipt['thermal_before'],receipt['thermal_after']
    if type(before) is not int or type(after) is not int or before<0 or after<0:raise ValueError('thermal coverage required')
    if not re.fullmatch(r'[A-Za-z0-9_-]+',receipt.get('trial','')) or not receipt.get('workload'):raise ValueError('named trial/workload required')
    rows=[row(l) for l in log_bytes.decode('utf-8').splitlines() if l.strip()]
    seen=set()
    for r in rows:
        if r['hit'] and r['begin_ns']>=0:
            key=(r['pid'],r['tid'],r['begin_ns'],r['end_ns'])
            if key in seen:raise ValueError('duplicate completed interval')
            seen.add(key)
        if r['hit'] and r['host_page']!=receipt['host_page_size']:raise ValueError('host page mismatch')
    hit=[r for r in rows if r['hit']];timed=[r for r in hit if r['cpu_ns']>=0 and r['wall_ns']>=0]
    summary=dict(variant=arm,trial=receipt['trial'],workload=receipt['workload'],kernel_sha256=want,qa=manifest['qa'],input_valid=True,rows=len(rows),hit_rows=len(hit),miss_rows=len(rows)-len(hit),timing_rows=len(timed),thermal_matched=before==after,device_result=True,rows_numeric=rows,geometry_is_not_physical_memory=True)
    summary['state']='hit_measured' if timed else 'hit_timing_unknown' if hit else 'no_hit_observed' if rows else 'coverage_unknown'
    for key in ['cpu_ns','wall_ns','minflt','majflt']:
        numbers=[r[key] for r in timed if r[key]>=0]
        summary[key]=dict(samples=len(numbers),sum=sum(numbers) if numbers else None,median=statistics.median(numbers) if numbers else None)
    summary['shape_histogram']=[dict(shape=list(k),count=sum(tuple(r[n] for n in ['words','guest_pages','host_page','span_bytes'])==k for r in hit)) for k in sorted({tuple(r[n] for n in ['words','guest_pages','host_page','span_bytes']) for r in hit})]
    return summary

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for n in ['manifest','receipt','log','output']:p.add_argument('--'+n,required=True)
    a=p.parse_args();out=Path(a.output)
    if out.exists():raise SystemExit('preserve existing evidence; choose new output')
    result={}
    try:result=validate(json.loads(Path(a.manifest).read_bytes()),json.loads(Path(a.receipt).read_bytes()),Path(a.log).read_bytes())
    except (ValueError,KeyError,TypeError,UnicodeDecodeError) as ex:result=dict(input_valid=False,state='invalid_input',error=str(ex))
    result['input_files']={n:dict(path=getattr(a,n),sha256=digest(Path(getattr(a,n)))) for n in ['manifest','receipt','log']}
    out.write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({k:v for k,v in result.items() if k not in ['rows_numeric','input_files']},ensure_ascii=False))
    return 0 if result['input_valid'] else 1
if __name__=='__main__':raise SystemExit(main())
