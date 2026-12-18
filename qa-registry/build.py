# SPDX-License-Identifier: GPL-3.0-or-later
"""GitHub Actions only: two measured Android kernels and equal-probe validation."""
from pathlib import Path
import collections,hashlib,json,os,re,shutil,struct,subprocess as sp,sys
if os.environ.get('GITHUB_ACTIONS')!='true':raise SystemExit('Builds and executable tests run only in GitHub Actions.')
QA=Path(__file__).resolve().parent;SRC=Path(os.environ['RUNNER_TEMP'])/'registry-src';OUT=QA.parent/'registry-results';OUT.mkdir(exist_ok=True)
BASE='72d455fa2989066a81b62ea94349eeaeaab1c8dd';PLAN=json.loads((QA/'plan.json').read_bytes())
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def run(*args):return sp.check_output(list(map(str,args)),cwd=SRC,stderr=sp.STDOUT).decode().strip()
def do(*args,**kw):sp.run(list(map(str,args)),cwd=SRC,check=True,timeout=kw.pop('timeout',600),**kw)
def record(path,obj):path.write_text(json.dumps(obj,indent=2)+'\n')
def apply(name):
    f=QA/(name+'.diff')
    assert sha(f)==PLAN[name.replace('-','_')]['sha256']
    do('git','apply','--check','--whitespace=error',f);do('git','apply','--whitespace=error',f)
def observe(n):
    apply('probe-'+n)
    assert run('git','hash-object','kernel/iokit.cpp')==next(r['observed_blob'] for r in PLAN['variants'] if r['variant']==n)
    assert sha(SRC/'kernel/registry_probe.hpp')==PLAN['header_sha256']
def restore():
    do('git','restore','--worktree','--','kernel/iokit.cpp','tests/host/iokittest.cpp')
    h=SRC/'kernel/registry_probe.hpp'
    if h.exists():h.unlink()
    assert not run('git','status','--porcelain','--untracked-files=no')
def check_pair_sources(A,B):
    def strip(b):
        for line in [b'#include "registry_probe.hpp"\n',b'  qa::RegistryFirstLoad qa_registry;\n',b'  qa_registry.bytes = static_cast<int64_t>(buf.size());\n']:
            assert b.count(line)==1;b=b.replace(line,b'',1)
        return b
    # Stripping the exact same observer yields the exact original A or production B blobs.
    return strip(A),strip(B)
def kernels():
    assert run('git','rev-parse','HEAD')==BASE
    manifest=dict(base=BASE,qa=os.environ['GITHUB_SHA'],ndk=os.environ['NDK_VER'],probe='IDROID_QA_REGISTRY=1',results={})
    plain={};observed={}
    for n in ['A','B']:
        if n=='B':apply('production')
        plain[n]=(SRC/'kernel/iokit.cpp').read_bytes();observe(n);observed[n]=(SRC/'kernel/iokit.cpp').read_bytes()
        assert set(run('git','diff','--name-only').splitlines())=={'kernel/iokit.cpp'}
        do('scripts/build.sh')
        dst=OUT/n;dst.mkdir(exist_ok=True);kernel=dst/'libikernel.so';shutil.copy2(SRC/'build/android/ikernel',kernel)
        data=kernel.read_bytes();assert data[:6]==b'\x7fELF\x02\x01' and struct.unpack_from('<H',data,18)[0]==183
        off=struct.unpack_from('<Q',data,32)[0];ent,num=struct.unpack_from('<HH',data,54)
        loads=[struct.unpack_from('<IIQQQQQQ',data,off+i*ent) for i in range(num) if struct.unpack_from('<I',data,off+i*ent)[0]==1]
        assert loads and all(l[7]>=16384 and l[2]%l[7]==l[3]%l[7] for l in loads)
        manifest['results'][n]=dict(kernel=sha(kernel),kernel_sha256=sha(kernel),path=n+'/libikernel.so',bytes=len(data),sources={'kernel/iokit.cpp':run('git','hash-object','kernel/iokit.cpp'),'kernel/registry_probe.hpp':run('git','hash-object','kernel/registry_probe.hpp')},min_load_align=min(l[7] for l in loads))
        shutil.copy2(SRC/'kernel/iokit.cpp',dst/'iokit.cpp');shutil.copy2(SRC/'kernel/registry_probe.hpp',dst/'registry_probe.hpp')
        # Remove observer first, then production. Every restore is checked against frozen source.
        do('git','apply','-R',QA/('probe-'+n+'.diff'))
        assert (SRC/'kernel/iokit.cpp').read_bytes()==plain[n]
        if n=='B':do('git','apply','-R',QA/'production.diff')
        assert not run('git','status','--porcelain','--untracked-files=no')
    stripped=check_pair_sources(observed['A'],observed['B']);assert stripped==(plain['A'],plain['B'])
    assert manifest['results']['A']['sources']['kernel/registry_probe.hpp']==manifest['results']['B']['sources']['kernel/registry_probe.hpp']
    assert manifest['results']['A']['kernel']!=manifest['results']['B']['kernel']
    manifest.update(same_header=True,same_probe_hooks=True,production_only_pair_difference=True,original_production_patch=PLAN['production']['sha256'],per_object_instrumentation=False)
    for name in ['plan.json','production.diff','tests.diff','probe-A.diff','probe-B.diff','registry_probe.hpp']:
        shutil.copy2(QA/name,OUT/name)
    record(OUT/'manifest.json',manifest);print(json.dumps(manifest,indent=2),flush=True)
def execute(binary,label,env):
    with (OUT/(label+'.stdout')).open('wb') as stdout,(OUT/(label+'.log')).open('wb') as stderr:
        r=sp.run([str(binary)],cwd=SRC,env=env,stdout=stdout,stderr=stderr,timeout=90)
    text=(OUT/(label+'.stdout')).read_text(errors='replace')
    assert r.returncode==0,(label,r.returncode,text[-1000:])
    print(label,text[-800:],flush=True)
    return (OUT/(label+'.log')).read_text(errors='replace')
def native():
    flags=['-std=gnu++20','-O1','-g','-UNDEBUG','-fno-exceptions','-fno-rtti','-pthread','-ffunction-sections','-fdata-sections','-Wl,--gc-sections']
    # This wrapper exists only in this tiny regression binary, never in the measured kernels.
    unit=OUT/'registry-probe-test';do('c++',*flags,'-I'+str(QA),QA/'registry_probe_test.cpp','-Wl,--wrap=clock_gettime','-o',unit)
    execute(unit,'probe-controls',dict(os.environ))
    summaries={}
    for n in ['A','B']:
        if n=='B':apply('production')
        apply('tests')  # Identical reference/multichunk fixture in A and B.
        observe(n)
        test=SRC/'tests/host/iokittest.cpp';s=test.read_text();assert s.count('int main() {')==1
        s=s.replace('int main() {','int main() {\n  idroid::log_init();',1)
        # A loaded parent's child must not be forced through load() again.
        anchor='  // io_registry_entry_get_property_bytes (2812):'
        assert s.count(anchor)==1
        s=s.replace(anchor,'''  {
    fflush(stdout);
    pid_t inherited = fork();
    if (inherited == 0) {
      std::string ignored;
      _exit(ask(2827, 0, {}, &ignored) == 0 ? 0 : 1);
    }
    fprintf(stderr, "qa.fixture inherited_pid=%d\\n", inherited);
    int status = 0;
    expect("inherited loaded registry stays loaded", inherited > 0 && waitpid(inherited, &status, 0) == inherited && status == 0, 1);
  }
''' +anchor,1)
        test.write_text(s)
        binary=OUT/(n+'-iokittest');sources=['tests/host/iokittest.cpp','kernel/iokit.cpp','kernel/path.cpp','kernel/darwin.cpp','kernel/shm.cpp','kernel/counter.cpp','kernel/log.cpp']
        do('c++',*flags,*sources,'-o',binary)
        summaries[n]={}
        for enabled in ['0','1']:
            label=n+'-'+enabled;log=execute(binary,label,dict(os.environ,IDROID_QA_REGISTRY=enabled))
            lines=[l for l in log.splitlines() if l.startswith('qa.registry schema=2 ')]
            inherited=[int(x) for x in re.findall(r'qa.fixture inherited_pid=(\d+)',log)]
            assert len(inherited)==1
            if enabled=='0':assert not lines
            else:
                assert lines
                records=[dict(re.findall(r'(\w+)=([^ ]+)',l)) for l in lines]
                pids=[int(r['pid']) for r in records];assert len(set(pids))==len(pids)
                assert not set(inherited)&set(pids)
                assert all(int(r['bytes'])>0 and int(r['cpu_ns'])>=0 and int(r['wall_ns'])>=0 for r in records)
                summaries[n]['bytes']=sorted(int(r['bytes']) for r in records)
                summaries[n]['loads']=len(records)
            summaries[n][enabled]=dict(success=True,rows=len(lines),inherited_child_not_reloaded=True)
        restore()
    assert summaries['A']['bytes']==summaries['B']['bytes'] and summaries['A']['loads']==summaries['B']['loads']
    record(OUT/'native-result.json',dict(base=BASE,qa=os.environ['GITHUB_SHA'],architecture=os.uname().machine,summary=summaries,synthetic_only=True,performance_claim=False))
    print(json.dumps(summaries,indent=2),flush=True)
if sys.argv[1]=='kernels':kernels()
elif sys.argv[1]=='native':native()
else:raise SystemExit('Unknown mode')
