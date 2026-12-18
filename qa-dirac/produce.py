# SPDX-License-Identifier: GPL-3.0-or-later
"""GitHub Actions producer for the frozen, independent kernel cohort."""
from pathlib import Path
import hashlib,json,os,re,shutil,struct,subprocess as sp
QA=Path(__file__).resolve().parent
SRC=Path(os.environ['RUNNER_TEMP'])/'dirac-src'
OUT=QA.parent/'dirac-results';OUT.mkdir(exist_ok=True)
BASE='72d455fa2989066a81b62ea94349eeaeaab1c8dd'
PLAN=json.loads((QA/'plan.json').read_bytes())
def run(*args):return sp.check_output(args,cwd=SRC,stderr=sp.STDOUT).decode().strip()
def do(*args):sp.run(args,cwd=SRC,check=True)
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def write_manifest(): (OUT/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
manifest=dict(base=BASE,qa=os.environ['GITHUB_SHA'],ndk=os.environ['NDK_VER'],instrumentation=False,results={},failures={})
assert run('git','rev-parse','HEAD')==BASE
# Source-only patch integrity, including Java-only #3079, is fixed before any build.
for n,p in PLAN.items():
 assert sha(QA/n/'production.diff')==p['production_patch']
 assert sha(QA/n/'tests.diff')==p['test_patch']
for n in ['A','3160','3023','3112','3161','3038','3034','3026','3046']:
 assert not run('git','status','--porcelain','--untracked-files=no')
 paths=[]
 try:
  if n!='A':
   p=PLAN[n];paths=sorted(p['sources']);assert p['kind']=='kernel'
   for file,v in p['sources'].items():assert run('git','hash-object',file)==v['old']
   do('git','apply','--check','--whitespace=error',QA/n/'production.diff')
   do('git','apply','--whitespace=error',QA/n/'production.diff')
   assert run('git','diff','--name-only').splitlines()==paths
   for file,v in p['sources'].items():assert run('git','hash-object',file)==v['new']
  print('Building isolated kernel',n,flush=True)
  do('scripts/build.sh')
  target=OUT/n;target.mkdir(exist_ok=True)
  kernel=target/'libikernel.so';shutil.copy2(SRC/'build/android/ikernel',kernel)
  data=kernel.read_bytes();assert data[:6]==b'\x7fELF\x02\x01' and struct.unpack_from('<H',data,18)[0]==183
  off=struct.unpack_from('<Q',data,32)[0];ent,count=struct.unpack_from('<HH',data,54)
  loads=[struct.unpack_from('<IIQQQQQQ',data,off+i*ent) for i in range(count) if struct.unpack_from('<I',data,off+i*ent)[0]==1]
  assert loads and all(p[7]>=16384 and p[2]%p[7]==p[3]%p[7] for p in loads)
  tools=Path(os.environ['ANDROID_NDK'])/'toolchains/llvm/prebuilt/linux-x86_64/bin'
  symbols=sp.check_output([str(tools/'llvm-nm'),'-S','--defined-only',str(kernel)]).decode()
  keys=['g_mutex_grants','g_rw_queues','g_live','g_notify_ring','g_entries','victims','g_proc_started','g_proc_thread','g_timer_thread']
  selected=[l for l in symbols.splitlines() if any(k in l for k in keys)]
  (target/'symbols.txt').write_text('\n'.join(selected)+'\n')
  (target/'readelf.txt').write_bytes(sp.check_output([str(tools/'llvm-readelf'),'-lW',str(kernel)]))
  manifest['results'][n]=dict(kernel_sha256=sha(kernel),bytes=kernel.stat().st_size,path=n+'/libikernel.so',elf_machine=183,min_load_align=min(p[7] for p in loads),sources=PLAN[n]['sources'] if n!='A' else {},base=BASE,production_patch_sha256=PLAN[n]['production_patch'] if n!='A' else None,probe=False)
  if n!='A':assert manifest['results'][n]['kernel_sha256']!=manifest['results']['A']['kernel_sha256']
 except Exception as ex:
  manifest['failures'][n]=str(ex);print('VARIANT FAILED',n,repr(ex),flush=True)
 finally:
  if paths:do('git','restore','--worktree','--',*paths)
  assert not run('git','status','--porcelain','--untracked-files=no')
  write_manifest()
for n in PLAN:
 d=OUT/'patches'/n;d.mkdir(parents=True,exist_ok=True)
 for f in ['production.diff','tests.diff','provenance.json']:shutil.copy2(QA/n/f,d/f)
shutil.copy2(QA/'plan.json',OUT/'plan.json')
assert not manifest['failures'],manifest['failures']
assert len(manifest['results'])==9
print(json.dumps(manifest,indent=2),flush=True)
