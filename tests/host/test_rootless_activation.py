# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual post-migration fwprep activation through its Java caller."""
import argparse
import os
from pathlib import Path
import plistlib
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--fwprep', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    assert os.environ.get('GITHUB_ACTIONS') == 'true' and os.geteuid() != 0
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    panel = Path('app/src/dev/idroid/panel')
    source = panel / 'SileoBootstrap.java'
    helper = args.fwprep.resolve()
    for variant in ('candidate', 'unchecked', 'coupled'):
        folder = output / variant
        folder.mkdir()
        java = folder / 'SileoBootstrap.java'
        raw = source.read_text()
        if variant == 'unchecked':
            before = '            if (p.exitValue() != 0) throw new IOException("rootless jobs or filters are not current; see fwprep-rootless-on.log");'
            assert raw.count(before) == 1
            raw = raw.replace(before, '')
        elif variant == 'coupled':
            before = '        runActivation(fwprep, root, "enable");'
            assert raw.count(before) == 1
            raw = raw.replace(before, before + '\n        enableTweakDaemons(fwprep, root);')
        java.write_text(raw)
        subprocess.run(['javac', '--release', '8', '-Xlint:all', '-Xlint:-options', '-Werror',
                        '-d', str(folder), str(java), 'tests/host/SileoActivationTest.java'], check=True)
        command = ['java', '-ea', '-cp', str(folder), 'dev.idroid.panel.SileoActivationTest', str(helper)]
        for case in ('healthy', 'cache-denied', 'cache-missing', 'filter-denied', 'watch'):
            root = folder / case / 'root'
            cache = root / 'System/Library/xpc/launchd.plist'
            jobs = root / 'private/var/jb/Library/LaunchDaemons'
            filters = root / 'System/Library/Caches/idroid/tweak-daemons'
            tweak = root / 'private/var/jb/usr/lib/TweakInject/Test.plist'
            for p in (cache, filters, tweak):
                p.parent.mkdir(parents=True, exist_ok=True)
            jobs.mkdir(parents=True)
            native = {'Label': 'native.keep', 'Program': '/usr/libexec/keep', 'RunAtLoad': True}
            old = {'Label': 'old.package', 'Program': '/var/jb/usr/bin/old'}
            key = '/System/Library/LaunchDaemons/dev.idroid.package.'
            original = {'LaunchDaemons': {'native.keep': native, key + 'old.plist': old}, 'untouched': b'exact'}
            cache.write_bytes(plistlib.dumps(original, fmt=plistlib.FMT_BINARY))
            before = cache.read_bytes()
            if case == 'cache-missing':
                cache.unlink()
            job = {'Label': 'new.package', 'Program': '/var/jb/usr/bin/new'}
            (jobs / 'new.plist').write_bytes(plistlib.dumps(job))
            tweak.write_bytes(plistlib.dumps({'Filter': {'Executables': ['exampled']}}))
            tweak.with_suffix('.dylib').write_bytes(b'synthetic, never loaded')
            filters.write_bytes(b'stale-daemon\n')
            backup = cache.with_suffix('.plist.orig')
            backup.write_bytes(b'independent original')
            stamp = cache.parent / '.policy'
            stamp.write_bytes(b'independent marker')
            if case == 'watch':
                version = root / 'System/Library/CoreServices/SystemVersion.plist'
                version.parent.mkdir(parents=True)
                version.write_bytes(plistlib.dumps({'ProductName': 'Watch OS'}))
            denied = cache.parent if case == 'cache-denied' else filters.parent if case == 'filter-denied' else None
            if denied:
                denied.chmod(0o555)
            result = subprocess.run([*command, str(root), str(case != 'healthy').lower()], capture_output=True, text=True, timeout=40)
            log = result.stdout + result.stderr
            (output / (variant + '-' + case + '.log')).write_text(log)
            print(variant, case, result.returncode, log, flush=True)
            try:
                if variant == 'unchecked' and case != 'healthy':
                    assert result.returncode != 0 and 'failed activation allowed boot' in log
                else:
                    assert result.returncode == 0, log
                if case in ('cache-denied', 'watch'):
                    assert cache.read_bytes() == before
                if case == 'cache-missing':
                    assert not cache.exists()
                assert backup.read_bytes() == b'independent original'
                assert stamp.read_bytes() == b'independent marker'
            finally:
                if denied:
                    denied.chmod(0o755)
            if case == 'watch':
                continue
            if case == 'cache-missing':
                cache.write_bytes(before)
            retry = subprocess.run([*command, str(root), 'false'], capture_output=True, text=True, timeout=40)
            (output / (variant + '-' + case + '-retry.log')).write_text(retry.stdout + retry.stderr)
            assert retry.returncode == 0, retry.stdout + retry.stderr
            expected = {'LaunchDaemons': {'native.keep': native, key + 'new.plist': job}, 'untouched': b'exact'}
            assert plistlib.loads(cache.read_bytes()) == expected
            assert filters.read_bytes() == b'exampled\n'
        # Package-only startup does not depend on a dormant plugin list.
        root = folder / 'packages-only' / 'root'
        cache = root / 'System/Library/xpc/launchd.plist'
        filters = root / 'System/Library/Caches/idroid/tweak-daemons'
        cache.parent.mkdir(parents=True)
        filters.parent.mkdir(parents=True)
        cache.write_bytes(plistlib.dumps({'LaunchDaemons': {'native.keep': native}}))
        filters.write_bytes(b'dormant\n')
        filters.parent.chmod(0o555)
        try:
            only = subprocess.run([*command, str(root), 'false', 'packages-only'], capture_output=True, text=True, timeout=40)
            log = only.stdout + only.stderr
            (output / (variant + '-packages-only.log')).write_text(log)
            if variant == 'coupled':
                assert only.returncode != 0 and 'healthy activation failed' in log, log
            else:
                assert only.returncode == 0, log
            assert filters.read_bytes() == b'dormant\n'
            disabled = subprocess.run([str(helper), 'sileo', 'disable', str(root)], capture_output=True, text=True, timeout=40)
            assert disabled.returncode == 0, disabled.stdout + disabled.stderr
        finally:
            filters.parent.chmod(0o755)
        # A requested opt-in can become unavailable during GuestFiles.install.
        # Use the real post-install decision and strict revoke, not only the pref.
        root = folder / 'runtime-unavailable' / 'root'
        cache = root / 'System/Library/xpc/launchd.plist'
        cache.parent.mkdir(parents=True)
        cache.write_bytes(plistlib.dumps({'LaunchDaemons': {key + 'old.plist': old}}))
        filters = root / 'System/Library/Caches/idroid/tweak-daemons'
        filters.parent.mkdir(parents=True)
        filters.write_bytes(b'stale-daemon\n')
        cache.parent.chmod(0o555)
        try:
            rejected = subprocess.run([*command, str(root), 'true', 'final'], capture_output=True, text=True, timeout=40)
            assert rejected.returncode == 0, rejected.stdout + rejected.stderr
        finally:
            cache.parent.chmod(0o755)
        recovered = subprocess.run([*command, str(root), 'false', 'final'], capture_output=True, text=True, timeout=40)
        (output / (variant + '-runtime-unavailable.log')).write_text(rejected.stdout + rejected.stderr + recovered.stdout + recovered.stderr)
        assert recovered.returncode == 0, recovered.stdout + recovered.stderr
        assert plistlib.loads(cache.read_bytes()) == {'LaunchDaemons': {}}
        assert not filters.exists()
    print('activation uses current jobs and filters; failures block boot and remain retryable')


if __name__ == '__main__':
    main()
