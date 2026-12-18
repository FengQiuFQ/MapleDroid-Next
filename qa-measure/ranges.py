# SPDX-License-Identifier: GPL-3.0-or-later
"""Build only three diagnostic kernels. No changes enter the upstream PRs."""
import hashlib
import json
import os
from pathlib import Path
import subprocess as sp

qa = Path(__file__).resolve().parent
src = Path(os.environ["RUNNER_TEMP"]) / "ab-src"
out = qa.parent / "range-results"
out.mkdir()
plan = json.loads((qa / "plan.json").read_bytes())


def run(*args):
    return sp.check_output(args, cwd=src, text=True).strip()


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def instrument():
    header = src / "kernel/shm.h"
    assert run("git", "hash-object", header) == "b023c64fa81067db38e67d0f7120b38a3e1e7d2c"
    with header.open("a") as f:
        f.write("""
namespace idroid::shm {
struct QaRange { const void* start; size_t size; };
void qa_count(QaRange table, QaRange reverse);
}
namespace idroid::ipc { shm::QaRange qa_reverse(); }
""")
    shm = src / "kernel/shm.cpp"
    assert run("git", "hash-object", shm) == "5cc94c497e75b27d95b35a5c41135ee69a141d5b"
    with shm.open("a") as f:
        f.write((qa / "residency.inc").read_text())
    with (src / "kernel/ipc.cpp").open("a") as f:
        f.write("""
namespace idroid::ipc {
shm::QaRange qa_reverse() {
  return {g_rev_all, sizeof(*g_rev_all) * kMaxTasks * kMaxPorts};
}
}
""")
    proc = src / "kernel/proc.cpp"
    once = "  if (!last_ns.compare_exchange_strong(last, now)) return;"
    text = proc.read_text()
    assert text.count(once) == 1
    proc.write_text(text.replace(once, once + """
  shm::qa_count({g->procs, sizeof(g->procs)}, ipc::qa_reverse());"""))


manifest = {"base": run("git", "rev-parse", "HEAD"), "results": {}}
assert manifest["base"] == "72d455fa2989066a81b62ea94349eeaeaab1c8dd"
for name in ["A", "3019", "3059"]:
    assert not run("git", "diff", "--name-only")
    if name != "A":
        p = plan[name]
        delta = qa / ("p" + name + ".diff")
        assert digest(delta) == p["patch"]
        assert run("git", "hash-object", p["path"]) == p["old"]
        run("git", "apply", "--whitespace=error", delta)
        assert run("git", "diff", "--name-only") == p["path"]
        assert run("git", "hash-object", p["path"]) == p["new"]
    instrument()
    files = run("git", "diff", "--name-only").splitlines()
    assert files == ["kernel/ipc.cpp", "kernel/proc.cpp", "kernel/shm.cpp", "kernel/shm.h"]
    if name != "A":
        run("git", "apply", "-R", "--check", delta)
        run("git", "apply", "-R", delta)
    instrumented = {f: run("git", "hash-object", f) for f in files}
    if name == "A":
        manifest["control_blobs"] = instrumented
    else:
        assert instrumented == manifest["control_blobs"]
        run("git", "apply", "--whitespace=error", delta)
    blobs = {f: run("git", "hash-object", f) for f in files}
    sp.run(["scripts/build.sh"], cwd=src, check=True)
    kernel = out / (name + ".so")
    kernel.write_bytes((src / "build/android/ikernel").read_bytes())
    manifest["results"][name] = {"kernel": digest(kernel), "sources": blobs}
    run("git", "restore", "--worktree", "--", *files)
assert len(set(r["kernel"] for r in manifest["results"].values())) == 3
(out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
print(json.dumps(manifest, indent=2))
