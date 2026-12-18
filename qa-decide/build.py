# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions-only: inspect previously built actual Bionic, build two independent #3038 kernels."""
from pathlib import Path
import hashlib,json,os,shutil,struct,subprocess as sp,sys,zipfile
if os.environ.get('GITHUB_ACTIONS')!='true':raise SystemExit('Executable validation/builds only in GitHub Actions.')
QA=Path(__file__).resolve().parent;SRC=Path(os.environ['RUNNER_TEMP'])/'decide-src';OUT=QA.parent/'decide-results';OUT.mkdir(exist_ok=True)
BASE='72d455fa2989066a81b62ea94349eeaeaab1c8dd';PLAN=json.loads((QA/'plan.json').read_bytes())
def run(*a,**kw):return sp.check_output(list(map(str,a)),cwd=SRC,**kw).decode().strip()
def do(*a,**kw):sp.run(list(map(str,a)),cwd=SRC,check=True,timeout=kw.pop('timeout',600),**kw)
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def saved(p,o):p.write_text(json.dumps(o,indent=2)+'\n')
TOOLS=Path(os.environ['ANDROID_NDK'])/'toolchains/llvm/prebuilt/linux-x86_64/bin'
# Inspect exact earlier binary artifact; no repeat of the #3046 pressure regression.
raw=OUT/'prior.zip'
with raw.open('wb') as f:sp.run(['gh','api','repos/FengQiuFQ/MapleDroid-Next/actions/artifacts/17197255441/zip'],stdout=f,check=True,timeout=120)
assert sha(raw)=='bb29c6e185267ceb0c503b283f7d5a8d021cc4668b0c48beda55e9b9af55d1b3'
from elfmeta import Elf
inspections={}
with zipfile.ZipFile(raw) as z:
 for n,expected in [('A','dfa19b1381f4dd548729ac9f94c241dd45133f08993417c1b666e11c654fa054'),('3046','ba093536da3aa853042dfb7807aef9890220ff0c3f61fb30d6ca88c6700f3c52')]:
  d=z.read(n+'/libikernel.so');assert hashlib.sha256(d).hexdigest()==expected;elf=Elf(d);inspections[n]=elf.report();binary=OUT/(n+'-prior.so');binary.write_bytes(d)
  for name in inspections[n]['functions']:
   s=elf.symbols[name];out=OUT/(n+'-'+name+'.asm');out.write_text(run(TOOLS/'llvm-objdump','-d','--demangle','--no-show-raw-insn','--start-address='+str(s['value']),'--stop-address='+str(s['value']+s['size']),binary)+'\n')
saved(OUT/'linked-tls.json',inspections);raw.unlink()
# Build only the worthwhile natural-hit word-span measurement. Same complete observer both arms.
assert run('git','rev-parse','HEAD')==BASE
manifest=dict(base=BASE,qa=os.environ['GITHUB_SHA'],probe='IDROID_QA_WORDSPAN=1',ndk='29.0.14206865',results={})
flags=['-std=gnu++20','-O2','-UNDEBUG','-fno-exceptions','-fno-rtti','-pthread','-ffunction-sections','-fdata-sections','-Wl,--gc-sections']
unit=OUT/'probe-unit';do('c++',*flags,'-I'+str(QA),QA/'word_probe_test.cpp','-Wl,--wrap=clock_gettime','-Wl,--wrap=getrusage','-o',unit)
with (OUT/'probe-unit.log').open('wb') as f:do(unit,stdout=f,stderr=sp.STDOUT)
for arm in ['A','B']:
 assert not run('git','status','--porcelain','--untracked-files=no')
 if arm=='B':
  assert sha(QA/'production.diff')==PLAN['production_sha256'];do('git','apply','--whitespace=error',QA/'production.diff')
 file=SRC/'kernel/loader.cpp';assert sha(file)==PLAN['plain_sha256'][arm]
 original=file.read_bytes();file.write_bytes((QA/'source'/(arm+'-observed.cpp')).read_bytes());assert sha(file)==PLAN['observed_sha256'][arm]
 h=SRC/'kernel/word_probe.hpp';shutil.copy2(QA/'word_probe.hpp',h);assert sha(h)==PLAN['header_sha256']
 assert run('git','diff','--name-only')=='kernel/loader.cpp'
 do('scripts/build.sh')
 target=OUT/arm;target.mkdir(exist_ok=True);kernel=target/'libikernel.so';shutil.copy2(SRC/'build/android/ikernel',kernel)
 elf=Elf(kernel.read_bytes());loads=[p for p in elf.ph if p[0]==1];assert all(p[7]>=16384 and p[2]%p[7]==p[3]%p[7] for p in loads)
 manifest['results'][arm]=dict(kernel=sha(kernel),path=arm+'/libikernel.so',min_load_align=min(p[7] for p in loads),loader_sha256=sha(file),observer_header_sha256=sha(h))
 shutil.copy2(file,target/'loader.cpp');shutil.copy2(h,target/'word_probe.hpp')
 # Run only the carried small loader regression with the new observer. No pressure tests.
 assert sha(QA/'tests.diff')==PLAN['tests_sha256'];do('git','apply','--whitespace=error',QA/'tests.diff')
 fixture=SRC/'tests/host/loaderwordstest.cpp';text=fixture.read_text();text=text.replace('int main() {','int main() {\n  idroid::log_init();',1);text=text.replace('#include "../../kernel/loader.cpp"','#include "../../kernel/loader.cpp"',1);fixture.write_text(text)
 binary=OUT/(arm+'-loader-test');do('c++',*flags,fixture,'kernel/log.cpp','-o',binary)
 for enabled in ['0','1']:
  env=dict(os.environ,IDROID_QA_WORDSPAN=enabled)
  with (OUT/(arm+'-'+enabled+'.log')).open('wb') as f:do(binary,stdout=f,stderr=sp.STDOUT,env=env,timeout=30)
  log=(OUT/(arm+'-'+enabled+'.log')).read_text();rows=[l for l in log.splitlines() if l.startswith('qa.wordspan ')]
  assert len(rows)==(1 if enabled=='1' else 0)
 do('git','restore','--worktree','--','kernel/loader.cpp')
 do('git','apply','-R',QA/'tests.diff');h.unlink()
 assert not run('git','status','--porcelain','--untracked-files=no')
assert manifest['results']['A']['observer_header_sha256']==manifest['results']['B']['observer_header_sha256']
assert manifest['results']['A']['kernel']!=manifest['results']['B']['kernel']
saved(OUT/'manifest.json',manifest)
with (OUT/'input-tests.log').open('wb') as f:sp.run(['python3','-m','unittest','-v','test_measure.py'],cwd=QA,stdout=f,stderr=sp.STDOUT,check=True,timeout=60)
for name in ['measure.py','test_measure.py','word_probe.hpp','plan.json','production.diff','provenance.json']:
 shutil.copy2(QA/name,OUT/name)
print(json.dumps(manifest,indent=2),flush=True)
