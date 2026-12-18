# SPDX-License-Identifier: GPL-3.0-or-later
"""Read-only queries used by the app-UID test launcher (not standalone).

app() sends a bounded shell script as the debuggable app's own UID.
T is the owner's scratch path, n the selected variant, D the host directory
of the extracted CI artifacts. No PIDs, addresses or page payloads are exported.
"""
def thread_snapshot(n):
    rows=app(r'''date +%s%3N
PIDS=$(ps -n -u 10691 -o PID,UID,COMM | awk '$2==10691 && /libikernel.so/ {print "/proc/" $1 "/status"}')
test -n "$PIDS"
cat $PIDS 2>/dev/null | awk '/^Threads:/{p++; t+=$2} /^VmRSS:/ {m+=$2} /^VmSwap:/ {f+=$2} /^RssAnon:/ {u+=$2} /^RssShmem:/ {s+=$2} END{print p+0,t+0,m+0,f+0,u+0,s+0}'
date +%s%3N''').split()
    assert len(rows)==8 and int(rows[1])>=2,rows
    return list(map(int,rows))
def pages(n):
    # Read only pagemap flags of complete array pages; each pair is checked for its own ELF.
    names=['g_mutex_grantsE','g_entriesE','g_liveE']
    selects=[]
    for name in names:
        line,=[s for s in (D/n/'symbols.txt').read_text().splitlines() if s.endswith(name)]
        addr,size=[int(x,16) for x in line.split()[:2]]
        lo=(addr+4095)//4096
        count=(addr+size)//4096-lo
        assert [lo,count] in [[0x663,15],[0x674,2],[0x641,1]]
        selects.append((lo,count))
    cmd_script=r'''date +%s%3N
for p in $(ps -n -u 10691 -o PID,UID,COMM | awk '$2==10691 && /libikernel.so/ {print $1}'); do
   [ "$(readlink /proc/$p/exe || true)" = "$T/NNN/libikernel.so" ] || continue
   a=$(awk '{print $22}' "/proc/$p/stat" 2>/dev/null || true)
   vals=$(
   {
'''.replace('NNN',n)
    for i,(lo,cnt) in enumerate(selects):
        cmd_script+='    echo "S '+str(i)+'"\n    dd if=/proc/$p/pagemap bs=8 skip='+str(lo)+' count='+str(cnt)+' 2>/dev/null | od -An -v -tu1\n'
    cmd_script+=r'''   } | awk '/^S /{j=$2;next}{for(i=8;i<=NF;i+=8){
     f=$i;n[j]++
     if(f>=128){r[j]++; if(f%2) x[j]++; if(int(f/32)%2) b[j]++}
     else if(f>=64) s[j]++
   }}END{for(k=0;k<3;k++)print n[k]+0,r[k]+0,x[k]+0,s[k]+0,b[k]+0}')
   b=$(awk '{print $22}' "/proc/$p/stat" 2>/dev/null || true)
   [ -n "$a" ] && [ "$a" = "$b" ] && echo P $vals
done
date +%s%3N'''
    raw=app(cmd_script, t=30).splitlines()
    rows=[list(map(int,l.split()[1:])) for l in raw[1:-1] if l.startswith('P ')]
    valid=[r for r in rows if len(r)==15 and r[0::5]==[15,2,1]]
    assert len(valid)>10,(len(valid),len(rows))
    return dict(start=int(raw[0]),end=int(raw[-1]),seen=len(rows),stable=len(valid),sums=list(map(sum,zip(*valid))),histogram=hist(valid))
def hist(valid):
    from collections import Counter
    return [[*k,count] for k,count in sorted(Counter(map(tuple,valid)).items())]
