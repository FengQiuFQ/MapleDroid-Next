# SPDX-License-Identifier: GPL-3.0-or-later
"""Execute the verified downloaded tools in the existing Actions guest firmware."""
import argparse
import os
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--home', type=Path, required=True)
    parser.add_argument('--fwprep', type=Path, required=True)
    parser.add_argument('--ikernel', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    assert os.environ.get('GITHUB_ACTIONS') == 'true', 'Actions-only fixture firmware'
    assert os.environ.get('IDROID_TARGET') == 'local', 'no device target'
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    panel = Path('app/src/dev/idroid/panel')
    subprocess.run(['javac', '--release', '8', '-Xlint:all', '-Xlint:-options', '-Werror',
                    '-d', str(output / 'classes'), str(panel / 'SileoBootstrap.java'),
                    str(panel / 'SileoDownload.java'), 'tests/host/SileoPayloadTest.java'], check=True)
    subprocess.run(['java', '-ea', '-cp', str(output / 'classes'),
                    'dev.idroid.panel.SileoPayloadTest', str(args.fwprep.resolve()),
                    str(args.home.resolve()), '--installed-firmware'], check=True, timeout=180)
    root = args.home.resolve() / 'root'
    cases = [
        ('shell', '/bin/sh', ['-c', "printf 'rootless-shell-actual-ok\\n'"], 'rootless-shell-actual-ok'),
        ('dpkg', '/var/jb/usr/bin/dpkg', ['--version'], "Debian 'dpkg'"),
        ('apt', '/var/jb/usr/bin/apt', ['--version'], 'apt '),
        ('apt-get', '/var/jb/usr/bin/apt-get', ['--version'], 'apt '),
        ('shebang', '/var/jb/usr/bin/uicache', [], None),
    ]
    for name, executable, argv, expected in cases:
        scratch = output / ('scratch-' + name)
        scratch.mkdir()
        command = [str(args.ikernel.resolve()), '--root', str(root), '--scratch',
                   str(scratch), '--panel-port', '0', '--sileo', executable, *argv]
        result = subprocess.run(command, capture_output=True, text=True, timeout=45)
        log = result.stdout + result.stderr
        (output / (name + '.log')).write_text(log)
        print('ROOTLESS_GUEST', name, 'exit', result.returncode, flush=True)
        print(log[-10000:], flush=True)
        assert result.returncode == 0, (name, result.returncode)
        assert expected is None or expected in result.stdout, (name, 'missing real program output')
    print('actual downloaded shell/dpkg/apt and script executed in installed guest firmware', flush=True)


if __name__ == '__main__':
    main()
