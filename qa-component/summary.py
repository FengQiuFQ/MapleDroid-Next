from pathlib import Path
from statistics import median
import json
d=Path(__file__).resolve().parent
src=json.loads((d/'device.json').read_text())
assert src['apk_unchanged'] and src['clean']
rows=src['rows']
assert ''.join(r['arm'] for r in rows)=='ABBABAAB'*2
assert all(r['verified']==[4,2563564] for r in rows)
print('thermal',sorted(set(r['thermal'] for r in rows)),'PSI range', min(r['psi_full10'] for r in rows),max(r['psi_full10'] for r in rows))
for k in ['fresh','compare','hit']:
 print(k)
 for j,den in [(1,1e6),(2,1e6),(3,1024),(4,1)]:
  series={arm:[r[k][j]/den for r in rows if r['arm']==arm] for arm in 'AB'}
  a,b=series.values()
  assert min(a+b)>=0
  print(('thread ms','wall ms','ART KiB','GC')[j-1], 'A',median(a),'B',median(b),'diff %',round(100*(median(b)/median(a)-1),3) if median(a) else '-', 'B lower',sum(y<x for x,y in zip(a,b)), 'ranges',min(a),max(a),min(b),max(b))
