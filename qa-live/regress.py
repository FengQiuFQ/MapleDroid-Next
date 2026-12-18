# SPDX-License-Identifier: GPL-3.0-or-later
"""Native ARM64 Actions validation, independent from cross-compilation."""
import json
import os
from pathlib import Path
import shutil
import subprocess as sp
QA=Path(__file__).resolve().parent
ROOT=QA.parent
OUT=ROOT/'live-regressions'
BASE='72d455fa2989066a81b62ea94349eeaeaab1c8dd'
FLAGS=['-std=gnu++20','-O2','-fno-exceptions','-fno-rtti','-pthread','-ffunction-sections','-fdata-sections','-Wl,--gc-sections']


def main():
    if os.environ.get('GITHUB_ACTIONS')!='true' or os.uname().machine!='aarch64':
        raise SystemExit('GitHub Actions native ARM64 only')
    OUT.mkdir()
    result={}
    def run(args,log):
        sp.run(list(map(str,args)),cwd=src,stdout=log,stderr=sp.STDOUT,check=True,timeout=120)
    src=Path(os.environ['RUNNER_TEMP'])/'native-src'
    sp.run(['git','worktree','add','--detach',str(src),BASE],cwd=ROOT,check=True)
    shutil.copyfile(QA/'path-default.cpp',src/'tests/host/engfeynpath.cpp')
    with (OUT/'metadata-default.log').open('wb') as log:
        run(['c++',*FLAGS,'tests/host/engfeynpath.cpp','kernel/path.cpp','kernel/darwin.cpp','-o','default-path'],log)
        run(['./default-path'],log)
    result['metadata_default']='8 cases, actual path.cpp/darwin.cpp, no config override'
    for label in ['A','3054','3055']:
        with (OUT/f'msg-{label}.log').open('wb') as log:
            if label!='A':
                run(['git','apply','--whitespace=error',QA/f'p{label}.diff'],log)
                run(['git','apply','--reverse','--check',QA/f'p{label}.diff'],log)
            run(['c++',*FLAGS,'tests/host/msgtest.cpp','kernel/ipc.cpp','kernel/shm.cpp','kernel/counter.cpp','-o','msg'],log)
            run(['./msg'],log)
            run(['git','restore','--worktree','--','kernel/ipc.cpp','tests/host/msgtest.cpp'],log)
        result[label]='real msgtest passed independently'
    (OUT/'results.json').write_text(json.dumps(result,indent=2)+'\n')


if __name__=='__main__':main()
