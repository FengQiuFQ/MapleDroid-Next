# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile only the real pacing state transitions; never needs an Android device."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
def block(s,sig):
    start=s.index(sig);end=s.index("{",start)+1;depth=1
    while depth:
        depth+=(s[end]=="{")-(s[end]=="}");end+=1
    return s[start:end]
NATIVE='#include <assert.h>\n#include <pthread.h>\n#include <stdint.h>\n#include <stdio.h>\ntypedef void ASurfaceTransactionStats;\nstatic pthread_mutex_t g_pace=PTHREAD_MUTEX_INITIALIZER;\nstatic pthread_cond_t g_committed=PTHREAD_COND_INITIALIZER;\nstatic int64_t g_pace_end,g_wait_ns,g_commit_deadline,g_retouch_end;\nstatic int g_drag,g_matched;\nstatic uintptr_t g_ticket,g_pending;\nstatic int64_t now=1000000000;\nstatic int64_t mono_ns(void){return now;}\n__FUNCTIONS__\nstatic void lift(void){\n pace(0,0,0);pace(8333333,40000000,1);\n g_pending=11;g_commit_deadline=now+8333333;\n now+=1000000;pace(8333333,1250000000,0);\n assert(g_pending==11 && g_matched && !g_drag);\n}\nint main(void){\n lift();int64_t deadline=g_commit_deadline;now+=2000000;press(8333333);\n assert(g_pending==11 && g_commit_deadline==deadline && !g_retouch_end);\n assert(g_pace_end==now+3*8333333);\n on_commit((void*)(uintptr_t)10,0);assert(g_pending==11);\n on_commit((void*)(uintptr_t)11,0);assert(!g_pending);\n lift();press(8333333);g_pending=12;press(8333333);assert(!g_pending && !g_pace_end);\n lift();press(0);assert(!g_pending && !g_pace_end);\n lift();now+=300000001;press(8333333);assert(!g_pending && !g_pace_end);\n lift();now=g_pace_end+1;press(8333333);assert(!g_pending && !g_pace_end);\n lift();press(10000000);assert(!g_pending && !g_pace_end);\n puts("retouch: original deadline, cancellation, expiry and stale callbacks: OK");\n}\n'
class DisplayRetouchTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which(os.environ.get("CC","cc")), "requires a C compiler")
    def test_real_native_pacing_transitions(self):
        s=(ROOT/"app/jni/display.c").read_text()
        methods="\n".join(block(s,x) for x in ("static void pace_locked(","static void pace(","static void press(","static void on_commit("))
        with tempfile.TemporaryDirectory() as d:
            p=Path(d);(p/"retouch.c").write_text(NATIVE.replace("__FUNCTIONS__",methods))
            subprocess.run([os.environ.get("CC","cc"),"-std=c11","-O1","-Wall","-Wextra","-Werror","-Wno-unused-variable","-pthread",str(p/"retouch.c"),"-o",str(p/"retouch")],check=True,timeout=30)
            subprocess.run([str(p/"retouch")],check=True,timeout=10)
if __name__=="__main__": unittest.main()
