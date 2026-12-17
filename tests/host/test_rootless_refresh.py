# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions-only source-executing refresh regressions and exact old-source controls."""
import argparse
import os
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    assert os.environ.get('GITHUB_ACTIONS') == 'true'
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    panel = Path('app/src/dev/idroid/panel')
    cases = {
        'staging': 'refresh staging must not follow guest .new links',
        'modes': 'archive directory mode must survive child extraction',
        'cancel': 'late cancellation must not publish readiness',
        'single-flight': 'second active download must not share staging',
    }
    for variant in ('candidate', 'before'):
        directory = output / variant
        directory.mkdir()
        sources = []
        for name in ('SileoBootstrap.java', 'SileoDownload.java'):
            path = directory / name
            data = (panel / name).read_bytes() if variant == 'candidate' else subprocess.check_output(
                ['git', 'show', '6dd92ebac6878d9c8e14bd0d325df637e8490551:' + str(panel / name)])
            path.write_bytes(data)
            sources.append(str(path))
        subprocess.run(['javac', '--release', '8', '-Xlint:all', '-Xlint:-options', '-Werror',
                        '-d', str(directory), *sources, 'tests/host/SileoRefreshReviewTest.java'], check=True)
        for case, failure in cases.items():
            result = subprocess.run(['java', '-ea', '-cp', str(directory),
                                     'dev.idroid.panel.SileoRefreshReviewTest', case],
                                    capture_output=True, text=True, timeout=20)
            log = result.stdout + result.stderr
            (output / (variant + '-' + case + '.log')).write_text(log)
            print(variant, case, 'exit', result.returncode, flush=True)
            print(log, flush=True)
            if variant == 'candidate':
                assert result.returncode == 0 and 'PASS rootless refresh ' + case in log
            else:
                assert result.returncode != 0 and failure in log, 'specific behavior did not fail'
    print('four real refresh paths and four exact compiling controls passed')


if __name__ == '__main__':
    main()
