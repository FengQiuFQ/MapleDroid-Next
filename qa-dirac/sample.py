# SPDX-License-Identifier: GPL-3.0-or-later
"""Read-only, bounded Android sampler. Never stages, starts, stops or replaces a process."""
from pathlib import Path,PurePosixPath
import argparse,hashlib,json,os,re,shlex,subprocess as sp,time

def bounded(argv,data=None,timeout=8):
    p=sp.Popen(argv,stdin=sp.PIPE if data is not None else sp.DEVNULL,stdout=sp.PIPE,stderr=sp.PIPE)
    try:
        out,err=p.communicate(data,timeout=timeout)
        return dict(returncode=p.returncode,stdout=out.decode('utf-8','replace'),stderr=err.decode('utf-8','replace'),timeout=False)
    except sp.TimeoutExpired as ex:
        p.kill()
        try:out,err=p.communicate(timeout=1)
        except sp.TimeoutExpired:out,err=ex.stdout or b'',ex.stderr or b''
        return dict(returncode=None,stdout=out.decode('utf-8','replace'),stderr=err.decode('utf-8','replace'),timeout=True)

def stat(line):
    # comm may contain spaces and parentheses; starttime disambiguates PID/TID reuse.
    end=line.rfind(')');begin=line.find('(')
    if begin<0 or end<begin:raise ValueError('malformed stat')
    fields=line[end+2:].split()
    return dict(pid=int(line[:begin]),comm=line[begin+1:end],state=fields[0],minflt=int(fields[7]),majflt=int(fields[9]),utime=int(fields[11]),stime=int(fields[12]),threads=int(fields[17]),starttime=int(fields[19]))

def parse_frame(text):
    frame=dict(complete=text.rstrip().endswith('FRAME_END'),processes=[],errors=[])
    proc=thread=None
    for line in text.splitlines():
        if line.startswith('PROC '):
            proc=dict(pid=int(line.split()[1]),threads=[]);thread=None;frame['processes'].append(proc)
        elif line.startswith('THREAD ') and proc is not None:
            thread=dict(tid=int(line.split()[1]));proc['threads'].append(thread)
        elif line.startswith('STAT ') and proc is not None:
            try:(thread if thread is not None else proc)['stat']=stat(line[5:])
            except (ValueError,IndexError) as ex:frame['errors'].append(str(ex))
        elif line.startswith('MEM ') and proc is not None:
            key,_,rest=line[4:].partition(':')
            try:proc.setdefault('memory_kib',{})[key]=int(rest.split()[0])
            except (ValueError,IndexError):frame['errors'].append('invalid memory field')
        elif line.startswith(('WCHAN ','SCHED ')) and thread is not None:thread.setdefault(line.split()[0].lower(),[]).append(line.split(' ',1)[1])
        elif line.startswith('ERROR '):frame['errors'].append(line[6:])
    return frame

def script(executable,threads):
    q=shlex.quote(executable)
    body='''set -u
EXE=EXACT_EXE
printf 'UPTIME '; cat /proc/uptime
for p in $(ps -n -u $(id -u) -o PID=); do
  case "$p" in ''|*[!0-9]*) continue;; esac
  e=$(readlink "/proc/$p/exe" 2>/dev/null) || continue
  [ "$e" = "$EXE" ] || continue
  echo "PROC $p"
  if [ -r "/proc/$p/stat" ]; then printf 'STAT '; cat "/proc/$p/stat"; else echo "ERROR stat:$p"; fi
  if [ -r "/proc/$p/smaps_rollup" ]; then
    sed -n -E '/^(Pss|Private_Dirty|SwapPss|Rss|Pss_Shmem):/s/^/MEM /p' "/proc/$p/smaps_rollup"
  else echo "ERROR smaps_rollup:$p"; fi
THREAD_BODY
  echo PROC_END
done
echo FRAME_END
'''.replace('EXACT_EXE',q)
    extra='''  for t in /proc/$p/task/*; do
    [ -d "$t" ] || continue
    echo "THREAD ${t##*/}"
    if [ -r "$t/stat" ]; then printf 'STAT '; cat "$t/stat"; else echo "ERROR threadstat:${t##*/}"; fi
    if [ -r "$t/wchan" ]; then printf 'WCHAN '; cat "$t/wchan"; printf '\\n'; fi
    if [ -r "$t/status" ]; then sed -n -E '/^(voluntary_ctxt_switches|nonvoluntary_ctxt_switches):/s/^/SCHED /p' "$t/status"; fi
  done'''
    return body.replace('THREAD_BODY',extra if threads else '')

def save(path,record):
    temp=path.with_suffix(path.suffix+'.tmp');temp.write_text(json.dumps(record,ensure_ascii=False,indent=2)+'\n',encoding='utf-8');os.replace(temp,path)

def validate(package,executable,duration,interval):
    if not re.fullmatch(r'[A-Za-z][A-Za-z0-9_]*(?:\.[A-Za-z][A-Za-z0-9_]*)+',package):raise ValueError('invalid package')
    p=PurePosixPath(executable)
    roots=[f'/data/user/0/{package}/files/dev/',f'/data/data/{package}/files/dev/']
    if '..' in p.parts or not any(str(p).startswith(r) for r in roots) or p.name!='libikernel.so':raise ValueError('explicit staged libikernel.so required')
    if not 1<=duration<=300 or not .5<=interval<=30:raise ValueError('duration 1..300 s and interval .5..30 s required')

def main(argv=None):
    p=argparse.ArgumentParser(description=__doc__)
    for name in ['serial','package','variant','manifest','executable','output','phase']:p.add_argument('--'+name,required=True)
    p.add_argument('--adb',default='adb');p.add_argument('--duration',type=float,default=20);p.add_argument('--interval',type=float,default=2);p.add_argument('--threads',action='store_true')
    args=p.parse_args(argv);validate(args.package,args.executable,args.duration,args.interval)
    out=Path(args.output)
    if out.exists():raise ValueError('preserve existing evidence; choose a new output')
    manifest_path=Path(args.manifest);manifest=json.loads(manifest_path.read_bytes());entry=manifest['results'][args.variant];expected=entry['kernel_sha256']
    adb=[args.adb,'-s',args.serial];app=adb+['shell','-T','run-as',args.package,'sh']
    rec=dict(variant=args.variant,phase=args.phase,base=manifest['base'],qa=manifest['qa'],kernel=expected,manifest_sha256=hashlib.sha256(manifest_path.read_bytes()).hexdigest(),executable=args.executable,frames=[],complete=False,mutates_device=False)
    start=time.monotonic();deadline=start+args.duration+20
    def call(command,data):
        budget=min(8,max(.05,deadline-time.monotonic()));before=time.monotonic_ns();r=bounded(command,data.encode(),budget);r.update(request_monotonic_ns=before,return_monotonic_ns=time.monotonic_ns());return r
    identity='set -eu\nid -u\nsha256sum '+shlex.quote(args.executable)+'\n'
    context='''date +%s%3N
printf 'THERMAL '; dumpsys thermalservice | grep 'Thermal Status' || true
cat /proc/pressure/memory || true
grep -E '^(MemAvailable|MemTotal|SwapFree):' /proc/meminfo || true
if dumpsys window windows | grep 'mCurrentFocus=' | grep -F PACKAGE >/dev/null; then echo FOREGROUND yes; else echo FOREGROUND no; fi
date +%s%3N
'''.replace('PACKAGE',shlex.quote(args.package))
    try:
        rec['identity_before']=call(app,identity);save(out,rec)
        r=rec['identity_before']
        if r['timeout'] or r['returncode'] or expected not in r['stdout'].split():raise RuntimeError('staged kernel identity not verified')
        rec['context_before']=call(adb+['shell','-T','sh'],context);save(out,rec)
        if rec['context_before']['timeout']:raise RuntimeError('context timeout')
        target=time.monotonic()+args.duration
        while time.monotonic()<target and time.monotonic()<deadline-8:
            r=call(app,script(args.executable,args.threads));r['parsed']=parse_frame(r['stdout']);rec['frames'].append(r);save(out,rec)
            if r['timeout'] or r['returncode'] or not r['parsed']['complete'] or not r['parsed']['processes']:raise RuntimeError('sampling gap, lost process, permission failure or timeout')
            if r['parsed']['errors']:raise RuntimeError('incomplete numeric coverage')
            delay=min(args.interval,max(0,target-time.monotonic()))
            if delay:time.sleep(delay)
        rec['context_after']=call(adb+['shell','-T','sh'],context)
        if rec['context_after']['timeout']:raise RuntimeError('context timeout')
        rec['identity_after']=call(app,identity);r=rec['identity_after']
        rec['complete']=not r['timeout'] and r['returncode']==0 and expected in r['stdout'].split()
        if not rec['complete']:raise RuntimeError('final identity not verified')
    except BaseException as ex:
        rec['error']=type(ex).__name__+': '+str(ex)
        if isinstance(ex,KeyboardInterrupt):rec['interrupted']=True
    finally:
        rec['elapsed_seconds']=time.monotonic()-start;save(out,rec)
    print(json.dumps(dict(output=str(out),complete=rec['complete'],frames=len(rec['frames']),error=rec.get('error')),ensure_ascii=False))
    return 0 if rec['complete'] else 1
if __name__=='__main__':raise SystemExit(main())
