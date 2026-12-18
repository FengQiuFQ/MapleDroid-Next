# SPDX-License-Identifier: GPL-3.0-or-later
import hashlib,json,os,re,subprocess as sp,zipfile
from pathlib import Path
qa=Path(__file__).resolve().parent
tmp=Path(os.environ['RUNNER_TEMP'])
src=tmp/'ab-src'
out=qa.parent/'device-results'
out.mkdir()
original=tmp/'official.apk'
lib='lib/arm64-v8a/libikernel.so'
def run(*argv):
    return sp.check_output(argv,cwd=src,stderr=sp.STDOUT).decode().strip()
def do(*argv):
    sp.run(argv,cwd=src,check=True)
def sha(data):
    return hashlib.sha256(data).hexdigest()
def unsigned_entries(path):
    with zipfile.ZipFile(path) as z:
        names=[e.filename for e in z.infolist() if not e.is_dir() and not e.filename.upper().startswith('META-INF/')]
        assert len(names)==len(set(names))
        return {n:sha(z.read(n)) for n in names}
plan=json.loads((qa/'plan.json').read_text())
assert set(plan)=={'2994','3019','3059','3072'}
ref=unsigned_entries(original)
assert lib in ref and 'classes.dex' in ref and 'lib/arm64-v8a/libreims_vgpu.so' in ref
assert run('git','rev-parse','HEAD')=='72d455fa2989066a81b62ea94349eeaeaab1c8dd'
do('apksigner','verify',original)
manifest={'base':run('git','rev-parse','HEAD'),'artifact':17189389927,'original_sha256':sha(original.read_bytes()),'ndk':os.environ['NDK_VER'],'plan':plan,'results':{}}
cert=None
for n in ['A',*plan]:
    assert not run('git','diff','--name-only')
    if n!='A':
        p=plan[n]
        file=p['path']
        assert run('git','hash-object',file)==p['old']
        patch=qa/('p'+n+'.diff')
        assert sha(patch.read_bytes())==p['patch']
        do('git','apply','--whitespace=error',patch)
        assert run('git','diff','--name-only')==file
        assert run('git','hash-object',file)==p['new']
    print('Building',n,flush=True)
    do('scripts/build.sh')
    kernel=src/'build/android/ikernel'
    kh=sha(kernel.read_bytes())
    if n!='A':
        assert kh!=manifest['results']['A']['kernel']
    with zipfile.ZipFile(original) as orig, zipfile.ZipFile(tmp/'unsigned.apk','w') as z:
        for info in orig.infolist():
            if info.filename.upper().startswith('META-INF/'): continue
            data=kernel.read_bytes() if info.filename==lib else orig.read(info)
            z.writestr(info,data)
    do('zipalign','-P','16','-f','4',tmp/'unsigned.apk',tmp/'aligned.apk')
    target=out/('device-'+n+'.apk')
    do('apksigner','sign','--ks',tmp/'ab.p12','--ks-pass','pass:android','--v4-signing-enabled','false','--out',target,tmp/'aligned.apk')
    signer=run('apksigner','verify','--print-certs',target)
    fp=re.search(r'certificate SHA-256 digest: ([a-f0-9]+)',signer).group(1)
    if cert is None: cert=fp
    assert fp==cert
    do('zipalign','-c','-P','16','4',target)
    got=unsigned_entries(target)
    assert got=={**ref,lib:kh}
    info={'kernel':kh,'apk':sha(target.read_bytes()),'cert':fp,'payloads':len(got),'nonkernel_equal':True}
    manifest['results'][n]=info
    print(n,info,flush=True)
    if n!='A':
        do('git','restore','--worktree','--',file)
assert len({v['kernel'] for v in manifest['results'].values()})==5
(out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print('Same signer; only libikernel.so differs across APK payloads.')
