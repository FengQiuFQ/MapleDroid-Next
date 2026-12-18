# SPDX-License-Identifier: GPL-3.0-or-later
"""GitHub Actions only: isolate, format, compile and execute each native candidate."""
import json,pathlib,subprocess,os,sys,hashlib,time,traceback
TOOLS=pathlib.Path(__file__).resolve().parent
SRC=pathlib.Path(sys.argv[1]).resolve();GROUP=sys.argv[2]
OUT=pathlib.Path(sys.argv[3]).resolve();OUT.mkdir(parents=True,exist_ok=True)
META=json.loads((TOOLS/'manifest.json').read_bytes());GROUPS=json.loads((TOOLS/'groups.json').read_bytes())
BASE=next(iter(META.values()))['base'];RESULTS={}
BASE_ENV=dict(os.environ,RUSTFLAGS='-Dwarnings',CARGO_TERM_COLOR='never',CARGO_BUILD_JOBS='2')
def save(p,v):p.write_text(json.dumps(v,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
def run(cmd,log,env=None,timeout=1500):
 print('RUN',' '.join(cmd),flush=True);t=time.monotonic()
 with log.open('wb') as out:
  try:p=subprocess.run(cmd,cwd=SRC,env=env or BASE_ENV,stdout=out,stderr=subprocess.STDOUT,timeout=timeout)
  except subprocess.TimeoutExpired:
   print('TIMEOUT',cmd,flush=True);return {'exit':124,'seconds':time.monotonic()-t,'log':log.name}
 if p.returncode:print(log.read_text(errors='replace')[-14000:],flush=True)
 return {'exit':p.returncode,'seconds':time.monotonic()-t,'log':log.name}
def git(*args):return subprocess.check_output(['git','-C',str(SRC),*args])

git('config','user.name','FengQiuFQ');git('config','user.email','251616687+FengQiuFQ@users.noreply.github.com');git('config','core.autocrlf','false')
assert git('rev-parse','HEAD').decode().strip()==BASE
for key in GROUPS[GROUP]:
 m=META[key];d=OUT/key;d.mkdir(exist_ok=True)
 row={'key':key,'idroid_pr':m['pr'],'base':BASE,'phases':{},'gpu_runtime_tests':'not run; cfg compile only','physical_gpu_or_guest_performance':'not measured'};RESULTS[key]=row
 try:
  # Restore only candidate-touched tracked sources; no clean/reset of any other work.
  git('restore','--source='+BASE,'--staged','--worktree','--',*m['changed_paths'])
  patch=TOOLS/'payload'/f'{key}.diff';assert hashlib.sha256(patch.read_bytes()).hexdigest()==m['patch_sha256']
  p=run(['git','apply','--check','--whitespace=error',str(patch)],d/'apply-check.log');row['phases']['apply']=p
  if p['exit']:continue
  p=run(['git','apply','--whitespace=error',str(patch)],d/'apply.log');assert p['exit']==0
  p=run(['cargo','fmt','--all'],d/'format.log');row['phases']['format']=p
  if p['exit']:continue
  (d/'native.diff').write_bytes(git('diff','--binary','--full-index',BASE,'--',*m['changed_paths']))
  # A linear private commit per single candidate, authored as the original change; no branch push.
  git('add','--',*m['changed_paths'])
  env=dict(BASE_ENV,GIT_AUTHOR_NAME=m['author']['name'],GIT_AUTHOR_EMAIL=m['author']['email'])
  msg=d/'commit-message.txt';msg.write_text(m['message'],encoding='utf-8')
  p=run(['git','commit','-s','-F',str(msg)],d/'commit.log',env)
  row['phases']['commit']=p
  if p['exit']:continue
  candidate=git('rev-parse','HEAD').decode().strip();row['candidate_commit']=candidate
  (d/'native.patch').write_bytes(git('format-patch','--stdout','--zero-commit','--no-signature','--full-index','-N','-1','HEAD'))
  # Patch export uses only this candidate's paths against the untouched exact native base.
  row['formatted_patch_sha256']=hashlib.sha256((d/'native.diff').read_bytes()).hexdigest()
  clippy=['cargo','clippy','-p','metal2vulkan','-p','metal2vulkan-runtime','--all-features','--all-targets','--','-D','warnings']
  p=run(clippy,d/'clippy-plain.log');row['phases']['clippy_plain']=p
  if p['exit']:continue
  env=dict(BASE_ENV,RUSTFLAGS='-Dwarnings --cfg m2v_gpu',CARGO_TARGET_DIR=str(SRC/'target/gpucfg'))
  p=run(clippy,d/'clippy-gpu-cfg.log',env);row['phases']['clippy_gpu_cfg']=p
  if p['exit']:continue
  cmd=['cargo','nextest','run','-p',m['crate'],'--all-features','--lib','-E',m['filter'],'--status-level','all','--failure-output','immediate','--no-fail-fast']
  p=run(cmd,d/'tests.log');row['phases']['tests']=p
  if p['exit']==0 and m.get('synthetic_gpu_cfg_filter'):
   # These named pool tests use synthetic handles and never open Vulkan. This is not device execution.
   env=dict(BASE_ENV,RUSTFLAGS='-Dwarnings --cfg m2v_gpu',CARGO_TARGET_DIR=str(SRC/'target/gpucfg'))
   cmd=['cargo','nextest','run','-p',m['crate'],'--all-features','--lib','-E',m['synthetic_gpu_cfg_filter'],'--status-level','all','--failure-output','immediate']
   p=run(cmd,d/'synthetic-rules.log',env);row['phases']['synthetic_rules']=p
   row['synthetic_gpu_cfg_tests']='executed only named fake-handle pool tests; no device or Vulkan loader opened'
  row['status']='passed_scoped_checks' if p['exit']==0 else 'failed_tests'
 except BaseException as e:
  row['exception']=repr(e);(d/'exception.txt').write_text(traceback.format_exc(),encoding='utf-8')
 finally:
  row.setdefault('status','failed_phase')
  save(d/'result.json',row);save(OUT/'results.json',RESULTS)
  # Return exactly to native base without rewriting a published history. Only detached QA commits exist here.
  subprocess.run(['git','-C',str(SRC),'checkout','--detach',BASE],check=False,capture_output=True)
  subprocess.run(['git','-C',str(SRC),'restore','--source='+BASE,'--staged','--worktree','--',*m['changed_paths']],check=False,capture_output=True)
  print(key,row['status'],flush=True)
sys.exit(0 if all(x['status']=='passed_scoped_checks' for x in RESULTS.values()) else 1)
