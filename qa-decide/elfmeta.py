# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import hashlib,json,struct
class Elf:
 def __init__(self,data):
  self.data=data;assert data[:6]==b'\x7fELF\x02\x01';self.machine=struct.unpack_from('<H',data,18)[0];assert self.machine==183
  off=struct.unpack_from('<Q',data,32)[0];size,n=struct.unpack_from('<HH',data,54);self.ph=[struct.unpack_from('<IIQQQQQQ',data,off+i*size) for i in range(n)]
  off=struct.unpack_from('<Q',data,40)[0];size,n,idx=struct.unpack_from('<HHH',data,58);self.sh=[struct.unpack_from('<IIQQQQIIQQ',data,off+i*size) for i in range(n)];self.symbols={}
  tab=next(s for s in self.sh if s[1]==2);strings=self.sh[tab[6]][4]
  for i in range(tab[4],tab[4]+tab[5],tab[9]):
   ni,info,oth,idx,val,length=struct.unpack_from('<IBBHQQ',data,i);name=data[strings+ni:data.index(0,strings+ni)].decode('utf-8','replace')
   if name:self.symbols[name]=dict(name=name,value=val,size=length,type=info&15,section=idx)
 def func(self,name):
  s=self.symbols[name];p=next(p for p in self.ph if p[0]==1 and p[3]<=s['value']<p[3]+p[5]);off=p[2]+s['value']-p[3];return self.data[off:off+s['size']]
 def report(self):
  tls=next(p for p in self.ph if p[0]==7)
  victims=[s for s in self.symbols.values() if s['name'].endswith('shed_under_pressureEvE7victims')];assert len(victims)==1
  names=['_Z17__init_static_tlsPv','_Z25__allocate_thread_mappingmm','pthread_create','__libc_init_main_thread_final']
  return dict(sha256=hashlib.sha256(self.data).hexdigest(),tls=dict(vaddr=tls[3],filesz=tls[5],memsz=tls[6],align=tls[7]),victims=victims[0],functions={n:dict(**self.symbols[n],code_sha256=hashlib.sha256(self.func(n)).hexdigest()) for n in names})
if __name__=='__main__':
 root=Path.cwd();paths={'A':root.parent/'artifacts/kernels/A/libikernel.so','3046':root.parent/'artifacts/kernels/3046/libikernel.so'}
 reports={n:Elf(p.read_bytes()).report() for n,p in paths.items()}
 (root/'linked-tls.json').write_text(json.dumps(reports,indent=2)+'\n',encoding='utf-8');print(json.dumps(reports,indent=2))
