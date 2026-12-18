# SPDX-License-Identifier: GPL-3.0-or-later
"""GitHub Actions only: fixed-base independent builds and scoped regressions."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess as sp
import sys
import zipfile

if os.environ.get('GITHUB_ACTIONS') != 'true':
    raise SystemExit('Execution is restricted to GitHub Actions.')
QA = Path(__file__).resolve().parent
SRC = Path(os.environ['CARSON_SRC'])
OUT = Path(os.environ['CARSON_OUT'])
OUT.mkdir(parents=True, exist_ok=True)
BASE = '72d455fa2989066a81b62ea94349eeaeaab1c8dd'
PLAN = json.loads((QA / 'port-plan.json').read_text())
DIAG = json.loads((QA / 'diagnostics/manifest.json').read_text())


def run(*cmd, **kwargs):
    print('+', *map(str, cmd), flush=True)
    return sp.run(list(map(str, cmd)), cwd=SRC, check=True, timeout=kwargs.pop('timeout', 600), **kwargs)


def output(*cmd):
    return sp.check_output(list(map(str, cmd)), cwd=SRC).decode().strip()


def blob(path):
    return output('git', 'hash-object', path) if (SRC / path).exists() else None


def patch(n, reverse=False, diag=False):
    path = QA / ('diagnostics' if diag else 'patches') / (str(n) + '.patch')
    args = ['git', 'apply', '--whitespace=error'] + (['-R'] if reverse else [])
    run(*args, '--check', path)
    run(*args, path)


def apply(n):
    if n.startswith('A-'): return
    for f in PLAN[n]['files']:
        assert blob(f['path']) == f['old'], f
    patch(n)
    for f in PLAN[n]['files']:
        assert blob(f['path']) == f['new'], f


def restore(n):
    if n.startswith('A-'): return
    patch(n, reverse=True)
    for f in PLAN[n]['files']:
        assert blob(f['path']) == f['old'], f


def hashfile(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def run_logged(name, cmd, **kwargs):
    with (OUT / (name + '.log')).open('w') as log:
        try:
            run(*cmd, stdout=log, stderr=sp.STDOUT, **kwargs)
        finally:
            print((OUT / (name + '.log')).read_text(errors='replace')[-5000:], flush=True)


assert output('git', 'rev-parse', 'HEAD') == BASE
assert not output('git', 'status', '--porcelain', '--untracked-files=no')
mode = sys.argv[1]
results = {'base': BASE, 'qa_sha': os.environ['GITHUB_SHA'], 'mode': mode, 'variants': {}}
try:
    if mode == 'gpu':
        rvg = Path(os.environ['RVG'])
        ndk = Path(os.environ['ANDROID_NDK'])
        tool = ndk / 'toolchains/llvm/prebuilt/linux-x86_64/bin'
        cxx = tool / 'aarch64-linux-android33-clang++'
        inc = ['-I', rvg / 'crates/reims-vgpu-graphics/include',
               '-I', rvg / 'crates/reims-vgpu-c/include', '-I', rvg / 'guest/kext/src', '-I', SRC / 'kernel']
        common = ['-std=c++17', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', *inc]
        with zipfile.ZipFile(os.environ['CARSON_OFFICIAL']) as z:
            libdir = OUT / 'link-lib'
            libdir.mkdir()
            lib = libdir / 'libreims_vgpu.so'
            lib.write_bytes(z.read('lib/arm64-v8a/libreims_vgpu.so'))
        variants = ['A-host', '3108', '3156', '3126', '3150', '3067']
        selected = os.environ.get('CARSON_GPU_VARIANTS', ','.join(variants)).split(',')
        assert set(selected) <= set(variants) and selected
        reuse = Path(os.environ.get('CARSON_REUSE', OUT / 'no-reuse'))
        previous = json.loads((reuse / 'result.json').read_text()) if (reuse / 'result.json').exists() else {}
        for n in variants:
            inputs = [(QA / 'base-gpu-host.cpp').read_bytes(), (QA / 'diagnostics' / (n + '.patch')).read_bytes()]
            if not n.startswith('A-'): inputs.append((QA / 'patches' / (n + '.patch')).read_bytes())
            if n == '3067': inputs.append((QA / 'refusal.py').read_bytes())
            fingerprint = hashlib.sha256(b'\0'.join(inputs)).hexdigest()
            prior = previous.get('variants', {}).get(n)
            if prior and prior.get('complete') and prior.get('input_fingerprint') == fingerprint:
                for p in reuse.iterdir():
                    if p.is_file() and p.name != 'result.json' and not (OUT / p.name).exists():
                        shutil.copyfile(p, OUT / p.name)
                assert hashfile(OUT / prior['binary']) == prior['sha256']
                rec = dict(prior, reused_from=previous['qa_sha'])
                results['variants'][n] = rec
                print('REUSED', n, rec['reused_from'], flush=True)
                continue
            if n not in selected:
                continue
            rec = {'patch': n, 'scoped_tests': [], 'input_fingerprint': fingerprint}
            diagnostic = False
            try:
                apply(n)
                test = {'3108': 'test_present_completion.py', '3156': 'test_gpu_present_waiters.py',
                        '3126': 'test_gpu_queue_owners.py', '3150': 'test_gpu_control_reply_storage.py'}
                if n in test:
                    env = dict(os.environ, DISPLAY_PRESENT_RVG=str(rvg),
                               DISPLAY_PRESENT_BASELINE=str(QA / 'base-gpu-host.cpp'),
                               CONTROL_REPLY_SANITIZERS='1')
                    run_logged(n + '-source-fixture', ['python3', '-B', 'tests/host/' + test[n]], env=env)
                    rec['scoped_tests'].append(test[n])
                if n == '3126':
                    run('c++', '-std=c++17', '-O1', '-g', '-UNDEBUG', '-pthread', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                        'tests/host/queueownerstest.cpp', '-o', OUT / 'queueowners-sanitized')
                    run_logged(n + '-lifecycle', [OUT / 'queueowners-sanitized'])
                    rec['scoped_tests'].append('queueownerstest-ASan-UBSan')
                if n == '3067':
                    run_logged(n + '-source-fixture', ['python3', '-B', QA / 'refusal.py',
                               QA / 'base-gpu-host.cpp', SRC / 'gpu/host/gpu-host.cpp', rvg, OUT / 'refusal'])
                    rec['scoped_tests'].append('refusal-source-replay-ASan-UBSan')
                obj = OUT / ('gpu-host-' + n + '.o')
                run(cxx, *common, '-c', 'gpu/host/gpu-host.cpp', '-o', obj)
                rec['production_object_sha256'] = hashfile(obj)
                patch(n, diag=True)
                diagnostic = True
                for f in DIAG[n]: assert blob(f['path']) == f['new']
                binary = OUT / ('libgpuhost-' + n + '.so')
                run(cxx, *common, 'gpu/host/gpu-host.cpp', '-o', binary, '-L', libdir, '-lreims_vgpu',
                    '-lmediandk', '-lnativewindow', '-landroid', '-static-libstdc++',
                    '-Wl,-z,max-page-size=16384', "-Wl,-rpath,$ORIGIN/../lib:$ORIGIN")
                run(tool / 'llvm-strip', binary)
                elf = output(tool / 'llvm-readelf', '-lW', '-dW', binary)
                (OUT / (n + '-elf.txt')).write_text(elf + '\n')
                loads = [line for line in elf.splitlines() if line.strip().startswith('LOAD')]
                assert loads and all(int(line.split()[-1], 16) >= 16384 for line in loads)
                rec.update(binary=binary.name, sha256=hashfile(binary), aligned_16k=True,
                           qa_counts_default='off', companion_library_sha256=hashfile(lib), complete=True)
            except Exception as exc:
                rec['complete'] = False
                rec['error'] = str(exc)
                print('VARIANT FAILED', n, rec['error'], flush=True)
            finally:
                if diagnostic: patch(n, reverse=True, diag=True)
                restore(n)
                results['variants'][n] = rec
                (OUT / 'result.json').write_text(json.dumps(results, indent=2) + '\n')
                print('FINISHED', n, json.dumps(rec), flush=True)
        assert set(results['variants']) >= set(selected)
        assert all(r.get('complete') for r in results['variants'].values()), results['variants']
    elif mode == 'native':
        flags = ['-std=gnu++20', '-O1', '-g', '-UNDEBUG', '-fno-exceptions', '-fno-rtti', '-pthread',
                 '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']
        for n in ['A-kernel', '3072', '3091']:
            apply(n)
            tests = ['scalertest'] if n == '3072' else ['iokittest'] if n == '3091' else ['scalertest', 'iokittest']
            rec = {'scoped_tests': []}
            # Use the extended scalar/NEON equality fixture on both A and #3072.
            testfile = SRC / 'tests/host/scalertest.cpp'
            saved = testfile.read_bytes()
            if n == 'A-kernel': testfile.write_bytes((QA / 'scalertest.cpp').read_bytes())
            for test in tests:
                sources = ['tests/host/scalertest.cpp', 'kernel/scaler.cpp', 'kernel/log.cpp'] if test == 'scalertest' else [
                    'tests/host/iokittest.cpp', 'kernel/iokit.cpp', 'kernel/path.cpp', 'kernel/darwin.cpp',
                    'kernel/shm.cpp', 'kernel/counter.cpp', 'kernel/log.cpp']
                sanitizers = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer'] if test == 'scalertest' else []
                binary = OUT / (n + '-' + test)
                run('c++', *flags, *sanitizers, *sources, '-o', binary)
                run_logged(n + '-' + test, [binary])
                rec['scoped_tests'].append(test)
            if n == 'A-kernel': testfile.write_bytes(saved)
            # Compile and run the same synthetic tests with the diagnostics enabled.
            patch(n, diag=True)
            for f in DIAG[n]: assert blob(f['path']) == f['new']
            sources = ['tests/host/scalertest.cpp', 'kernel/scaler.cpp', 'kernel/log.cpp']
            measured = OUT / (n + '-diagnostic-scaler')
            run('c++', *flags, *sources, '-o', measured)
            run_logged(n + '-diagnostic-scaler', [measured], env=dict(os.environ, IDROID_QA_CARSON='1'),
                       preexec_fn=lambda: os.dup2(2, 1000))
            assert 'carson schema=1' in (OUT / (n + '-diagnostic-scaler.log')).read_text()
            patch(n, reverse=True, diag=True)
            restore(n)
            results['variants'][n] = rec
    elif mode == 'android':
        for n in ['A-kernel', '3072', '3091']:
            apply(n)
            patch(n, diag=True)
            run('scripts/build.sh', timeout=900)
            binary = OUT / ('libikernel-' + n + '.so')
            shutil.copyfile(SRC / 'build/android/ikernel', binary)
            results['variants'][n] = dict(binary=binary.name, sha256=hashfile(binary),
                                          qa_counts_default='off')
            patch(n, reverse=True, diag=True)
            restore(n)
    else:
        raise SystemExit('unknown mode')
    assert not output('git', 'status', '--porcelain', '--untracked-files=no')
    results['complete'] = True
finally:
    (OUT / 'result.json').write_text(json.dumps(results, indent=2) + '\n')
