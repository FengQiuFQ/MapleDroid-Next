# SPDX-License-Identifier: GPL-3.0-or-later
"""Current-base carried regression fixtures; executed only in GitHub Actions."""
from pathlib import Path
import hashlib,json,os,subprocess as sp
QA=Path(__file__).resolve().parent;SRC=Path(os.environ['RUNNER_TEMP'])/'dirac-tests';OUT=QA.parent/'dirac-regressions';OUT.mkdir(exist_ok=True)
PLAN=json.loads((QA/'plan.json').read_bytes());BASE='72d455fa2989066a81b62ea94349eeaeaab1c8dd'
def run(argv,log,timeout=120):
 r=sp.run(argv,cwd=SRC,capture_output=True,timeout=timeout);log.write(r.stdout+r.stderr);log.flush();print('command',argv,'exit',r.returncode,flush=True)
 if r.returncode:raise RuntimeError(f'command exited {r.returncode}: {argv}')
def text(*a):return sp.check_output(a,cwd=SRC).decode().strip()
flags=['c++','-std=gnu++20','-O2','-fno-exceptions','-fno-rtti','-pthread','-ffunction-sections','-fdata-sections','-Wl,--gc-sections']
commands={
 '3160':[['tests/host/keventidletest.cpp','kernel/kevent.cpp','kernel/commpage.cpp','kernel/counter.cpp','kernel/darwin.cpp','kernel/shm.cpp','kernel/log.cpp']],
 '3023':[['tests/host/syncresettest.cpp']],
 '3161':[['-Wl,--wrap=unlink','tests/host/socktest.cpp','kernel/bsd_net.cpp','kernel/shm.cpp','kernel/counter.cpp','kernel/darwin.cpp']],
 '3038':[['tests/host/loaderwordstest.cpp']],
 '3034':[['tests/host/msgtest.cpp','kernel/ipc.cpp','kernel/shm.cpp','kernel/counter.cpp']],
 '3026':[['tests/host/aiotest.cpp','kernel/shm.cpp','kernel/counter.cpp','kernel/darwin.cpp']],
}
result=dict(base=BASE,qa=os.environ['GITHUB_SHA'],architecture=os.uname().machine,results={})
assert result['architecture']=='aarch64' and text('git','rev-parse','HEAD')==BASE
for n in ['3160','3023','3112','3161','3038','3034','3026','3079','3046']:
 with (OUT/(n+'.log')).open('wb') as log:
  try:
   assert not text('git','status','--porcelain','--untracked-files=no')
   for name in ['production','tests']:
    patch=QA/n/(name+'.diff');assert hashlib.sha256(patch.read_bytes()).hexdigest()==PLAN[n][name+'_patch' if name=='production' else 'test_patch']
    if patch.stat().st_size:run(['git','apply','--whitespace=error',str(patch)],log)
   if n in commands:
    binary=OUT/(n+'-test')
    run(flags+commands[n][0]+['-o',str(binary)],log)
    run(['timeout','100',str(binary)]+(['--lazy-only'] if n=='3160' else []),log,timeout=110)
    result['results'][n]=dict(state='passed',runtime=True)
   elif n=='3079':
    target=OUT/'java';target.mkdir(exist_ok=True)
    run(['javac','--release','8','-d',str(target),'app/src/dev/idroid/panel/BundleAssets.java','tests/host/BundleAssetsTest.java'],log)
    run(['timeout','30','java','-cp',str(target),'dev.idroid.panel.BundleAssetsTest'],log,timeout=40)
    result['results'][n]=dict(state='passed',runtime=True)
   else:
    # These PRs carry no independent fixture. Verify the real changed object here;
    # the Android cohort job additionally compiles and links each complete kernel.
    for source in PLAN[n]['sources']:
     if source.endswith('.cpp'):run(flags[:-1]+['-c',source,'-o',str(OUT/(n+'.o'))],log)
    result['results'][n]=dict(state='compile_only',runtime=False,reason='No carried independent fixture; no runtime claim.')
  except Exception as ex:
   result['results'][n]=dict(state='failed',reason=str(ex));print('FAILED',n,repr(ex),flush=True)
  finally:
   sp.run(['git','restore','--worktree','.'],cwd=SRC,check=True)
   # Remove only our known newly added test files; no broad clean operation.
   for path in ['tests/host/syncresettest.cpp','tests/host/loaderwordstest.cpp']:
    candidate=SRC/path
    if candidate.exists() and sp.run(['git','ls-files','--error-unmatch',path],cwd=SRC,capture_output=True).returncode:candidate.unlink()
   (OUT/'regressions.json').write_text(json.dumps(result,indent=2)+'\n')
print(json.dumps(result,indent=2),flush=True)
assert all(v['state']!='failed' for v in result['results'].values())
