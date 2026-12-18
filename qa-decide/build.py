# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions-only recovery: reuse completed A/TLS inspection, build B, validate on ARM64."""
from pathlib import Path
import hashlib,json,os,shutil,subprocess as sp,sys,zipfile
if os.environ.get('GITHUB_ACTIONS')!='true':raise SystemExit('Builds/tests only in GitHub Actions.')
from elfmeta import Elf
QA=Path(__file__).resolve().parent;SRC=Path(os.environ['RUNNER_TEMP'])/'decide-src';OUT=QA.parent/'decide-results';OUT.mkdir(exist_ok=True)
BASE='72d455fa2989066a81b62ea94349eeaeaab1c8dd';PLAN=json.loads((QA/'plan.json').read_bytes())
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def run(*a):return sp.check_output(list(map(str,a)),cwd=SRC).decode().strip()
def do(*a,**kw):sp.run(list(map(str,a)),cwd=SRC,check=True,timeout=kw.pop('timeout',600),**kw)
def record(name,d):(OUT/name).write_text(json.dumps(d,indent=2)+'\n')
def observed(arm):
 f=SRC/'kernel/loader.cpp';assert sha(f)==PLAN['plain_sha256'][arm]
 f.write_bytes((QA/'source'/(arm+'-observed.cpp')).read_bytes());assert sha(f)==PLAN['observed_sha256'][arm]
 shutil.copy2(QA/'word_probe.hpp',SRC/'kernel/word_probe.hpp');assert sha(SRC/'kernel/word_probe.hpp')==PLAN['header_sha256']
def restore():
 do('git','restore','--worktree','--','kernel/loader.cpp')
 for path in ['tests/host/loaderwordstest.cpp','kernel/word_probe.hpp']:
  file=SRC/path
  if file.exists():file.unlink()
 assert not run('git','status','--porcelain','--untracked-files=no')
def kernel_info(arm,build_head):
 file=OUT/arm/'libikernel.so';elf=Elf(file.read_bytes());loads=[p for p in elf.ph if p[0]==1];assert loads and all(p[7]>=16384 and p[2]%p[7]==p[3]%p[7] for p in loads)
 assert sha(OUT/arm/'loader.cpp')==PLAN['observed_sha256'][arm] and sha(OUT/arm/'word_probe.hpp')==PLAN['header_sha256']
 return dict(kernel=sha(file),path=arm+'/libikernel.so',min_load_align=min(p[7] for p in loads),source_sha256=sha(OUT/arm/'loader.cpp'),observer_header_sha256=sha(OUT/arm/'word_probe.hpp'),build_head=build_head)
if sys.argv[1]=='kernels':
 # Preserve the completed A and exact TLS disassembly from the first attempt, not its failed fixture.
 archive=OUT/'resume.zip'
 with archive.open('wb') as f:sp.run(['gh','api','repos/FengQiuFQ/MapleDroid-Next/actions/artifacts/17212563100/zip'],stdout=f,check=True,timeout=150)
 assert sha(archive)=='a628ae7dd14ffdffc036b5d3efece49c7357589420936e053b1b55d9d7a09df7'
 with zipfile.ZipFile(archive) as z:
  for name in z.namelist():
   if name.startswith('A/') or name.endswith('.asm') or name=='linked-tls.json':
    path=OUT/name;assert OUT in path.resolve().parents;path.parent.mkdir(parents=True,exist_ok=True);path.write_bytes(z.read(name))
 archive.unlink()
 manifest=dict(base=BASE,qa=os.environ['GITHUB_SHA'],probe='IDROID_QA_WORDSPAN=1',results={},same_observation=True,reused_A_from_run=50267298239,pressure_tests_reused_from=50239936432)
 manifest['results']['A']=kernel_info('A','74deb5331d13b002ef342e9ac3d4c6f2f0796d10')
 assert sha(QA/'production.diff')==PLAN['production_sha256'];do('git','apply','--whitespace=error',QA/'production.diff');observed('B');do('scripts/build.sh')
 target=OUT/'B';target.mkdir(exist_ok=True)
 for source,name in [(SRC/'build/android/ikernel','libikernel.so'),(SRC/'kernel/loader.cpp','loader.cpp'),(SRC/'kernel/word_probe.hpp','word_probe.hpp')]:shutil.copy2(source,target/name)
 manifest['results']['B']=kernel_info('B',os.environ['GITHUB_SHA']);assert manifest['results']['A']['kernel']!=manifest['results']['B']['kernel']
 restore();record('manifest.json',manifest)
 for name in ['measure.py','test_measure.py','plan.json','word_probe.hpp','production.diff','provenance.json']:shutil.copy2(QA/name,OUT/name)
 print(json.dumps(manifest,indent=2),flush=True)
elif sys.argv[1]=='native':
 assert os.uname().machine=='aarch64'
 do('sh','-n',QA/'entry.sh')
 flags=['-std=gnu++20','-O2','-UNDEBUG','-fno-exceptions','-fno-rtti','-pthread','-ffunction-sections','-fdata-sections','-Wl,--gc-sections']
 unit=OUT/'probe-unit';do('c++',*flags,'-I'+str(QA),QA/'word_probe_test.cpp','-Wl,--wrap=clock_gettime','-Wl,--wrap=getrusage','-o',unit)
 with (OUT/'probe-unit.log').open('wb') as f:do(unit,stdout=f,stderr=sp.STDOUT)
 for arm in ['A','B']:
  if arm=='B':do('git','apply','--whitespace=error',QA/'production.diff')
  observed(arm);do('git','apply','--whitespace=error',QA/'tests.diff')
  fixture=SRC/'tests/host/loaderwordstest.cpp';s=fixture.read_text()
  # Link the real logger exactly once; the carried fixture had its own fatal stub.
  fatal='void idroid::fatal(const char*, ...) { std::abort(); }'
  assert s.count(fatal)==1;s=s.replace(fatal,'',1)
  # A deliberately writes complete guest pages; keep B's narrow-span assertions.
  if arm=='A':
   for before,after in [('writes[0].first == base + page - 16 && writes[0].second == 16','writes[0].first == base && writes[0].second == page'),('writes[1].first == base + page && writes[1].second == 4','writes[1].first == base + page && writes[1].second == page')]:
    assert s.count(before)==1;s=s.replace(before,after,1)
  assert s.count('int main() {')==1;s=s.replace('int main() {','int main() {\n  idroid::log_init();',1)
  fixture.write_text(s);shutil.copy2(fixture,OUT/(arm+'-loaderwordstest.cpp'))
  exe=OUT/(arm+'-loader-test');do('c++',*flags,fixture,'kernel/log.cpp','-o',exe)
  for enabled in ['0','1']:
   with (OUT/(arm+'-'+enabled+'.log')).open('ab') as f:do(exe,stdout=f,stderr=sp.STDOUT,env=dict(os.environ,IDROID_QA_WORDSPAN=enabled),timeout=30)
   text=(OUT/(arm+'-'+enabled+'.log')).read_text();rows=[l for l in text.splitlines() if l.startswith('qa.wordspan ')]
   assert len(rows)==(1 if enabled=='1' else 0)
  restore()
 with (OUT/'input-tests.log').open('wb') as f:sp.run(['python3','-m','unittest','-v','test_measure.py'],cwd=QA,stdout=f,stderr=sp.STDOUT,check=True,timeout=45)
 record('native.json',dict(qa=os.environ['GITHUB_SHA'],architecture=os.uname().machine,arms=['A','B'],probe='passed',parser_tests='passed',pressure_regression_repeated=False))
else:raise SystemExit('Choose kernels or native')
