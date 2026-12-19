# SPDX-License-Identifier: GPL-3.0-or-later
"""Real fwprep package removal plus the production Java pre-boot decision."""
import argparse
import os
from pathlib import Path
import plistlib
import subprocess

REPO = Path(__file__).resolve().parents[2]
KEY = '/System/Library/LaunchDaemons/dev.idroid.package.'
NATIVE = {'Label': 'native.keep', 'RunAtLoad': True, 'KeepAlive': {'SuccessfulExit': False}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fwprep', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--negative-control', action='store_true')
    args = parser.parse_args()
    assert os.geteuid() != 0, 'permission fixture needs an ordinary unprivileged runner'
    out = args.output.resolve()
    out.mkdir(parents=True)
    panel = REPO / 'app/src/dev/idroid/panel'
    source = panel / 'SileoBootstrap.java'
    if args.negative_control:
        raw = source.read_text()
        old = '            if (p.exitValue() != 0) throw new IOException("rootless package jobs remain; see fwprep-rootless-off.log");'
        assert raw.count(old) == 1
        source = out / 'SileoBootstrap.java'
        source.write_text(raw.replace(old, ''))
    classes = out / 'classes'
    subprocess.run(['javac', '--release', '8', '-Xlint:all', '-Xlint:-options', '-Werror', '-d', str(classes),
                    str(source), str(REPO / 'tests/host/SileoDisableTest.java')], check=True)
    command = ['java', '-ea', '-cp', str(classes), 'dev.idroid.panel.SileoDisableTest']
    for name in ['ordinary', 'disabled', 'wide-stale', 'failed-retry']:
        root = out / name / 'root'
        xpc = root / 'System/Library/xpc'
        xpc.mkdir(parents=True)
        cache = xpc / 'launchd.plist'
        package = KEY + ('\u5305.plist' if name == 'wide-stale' else 'example.plist')
        doc = {'LaunchDaemons': {'native.keep': NATIVE}, 'unrelated': [False, 3, b'unchanged']}
        if name != 'ordinary':
            doc['LaunchDaemons'][package] = {'Label': 'package.example', 'Program': '/var/jb/usr/bin/example'}
        cache.write_bytes(plistlib.dumps(doc, fmt=plistlib.FMT_BINARY))
        before = cache.read_bytes()
        backup = xpc / 'launchd.plist.orig'
        backup.write_bytes(b'preserve independent source, even when invalid')
        stamp = xpc / '.policy'
        stamp.write_bytes(b'preserve independent stamp')
        payload = root / 'private/var/jb/user-data'
        if name not in ('ordinary', 'wide-stale'):
            payload.parent.mkdir(parents=True)
            payload.write_bytes(b'user payload, never removed')
        filters = root / 'System/Library/Caches/idroid/tweak-daemons'
        if name != 'ordinary':
            filters.parent.mkdir(parents=True)
            filters.write_bytes(b'exampled\n')
        if name == 'failed-retry':
            xpc.chmod(0o555)
            failure = subprocess.run([*command, str(args.fwprep.resolve()), str(root), 'true'], capture_output=True, text=True)
            (out / (name + '-rejected.log')).write_text(failure.stdout + failure.stderr)
            try:
                assert failure.returncode == 0, failure.stdout + failure.stderr
                assert cache.read_bytes() == before, 'failed removal changed cached jobs'
            finally:
                xpc.chmod(0o755)
        # Ordinary roots must not even start a missing helper. All other cases
        # use the real full-package CLI, including a retry after failed write.
        helper = args.fwprep.resolve() if name != 'ordinary' else out / 'missing-helper'
        success = subprocess.run([*command, str(helper), str(root), 'false'], capture_output=True, text=True)
        (out / (name + '.log')).write_text(success.stdout + success.stderr)
        assert success.returncode == 0, success.stdout + success.stderr
        actual = plistlib.loads(cache.read_bytes())
        expected = {'LaunchDaemons': {'native.keep': NATIVE}, 'unrelated': [False, 3, b'unchanged']}
        assert actual == expected, 'disabled boot retained package jobs or altered native jobs'
        assert not filters.exists(), 'disabled boot retained daemon filter list'
        assert backup.read_bytes() == b'preserve independent source, even when invalid'
        assert stamp.read_bytes() == b'preserve independent stamp'
        if name not in ('ordinary', 'wide-stale'):
            assert payload.read_bytes() == b'user payload, never removed'
        print('PASS rootless-off ' + name)
    print('rootless disabled cleanup passed')


if __name__ == '__main__':
    main()
