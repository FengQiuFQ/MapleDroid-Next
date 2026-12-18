# SPDX-License-Identifier: GPL-3.0-or-later
"""Build only four diagnostic kernels. No changes enter the upstream PRs."""
import hashlib
import json
import os
import re
from pathlib import Path
import subprocess as sp

qa = Path(__file__).resolve().parent
src = Path(os.environ["RUNNER_TEMP"]) / "ab-src"
out = qa.parent / "task-results"
out.mkdir()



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
namespace idroid::ipc { shm::QaRange qa_tasks(); }
""")
    shm = src / "kernel/shm.cpp"
    assert run("git", "hash-object", shm) == "5cc94c497e75b27d95b35a5c41135ee69a141d5b"
    with shm.open("a") as f:
        f.write((qa / "residency.inc").read_text())
    with (src / "kernel/ipc.cpp").open("a") as f:
        f.write("""
namespace idroid::ipc {
shm::QaRange qa_tasks() {
  // Both layouts span the same bytes. Include ring payloads even when out of line.
  const auto end = reinterpret_cast<uintptr_t>(g) + sizeof(*g);
  return {g->tasks, end - reinterpret_cast<uintptr_t>(g->tasks)};
}
}
""")
    proc = src / "kernel/proc.cpp"
    once = "  if (!last_ns.compare_exchange_strong(last, now)) return;"
    text = proc.read_text()
    assert text.count(once) == 1
    text = text.replace(once, once + """
  shm::qa_count({g->procs, sizeof(g->procs)}, ipc::qa_tasks());""")
    # Time the whole CLOEXEC_DEFAULT loop. Count its input only after stopping the clock.
    # Include any network snapshot, exclude SETEXEC and never record fd numbers or paths.
    first = "  if (flags & 0x4000) {  // CLOEXEC_DEFAULT:"
    last = "  if (flags & 0x400) (void)proc::setsid();"
    assert text.count(first) == 1 and text.count(last) == 1
    text = text.replace("#include <unistd.h>", "#include <time.h>\n#include <unistd.h>")
    text = text.replace(first, """
  const bool qa_spawn = !setexec && (flags & 0x4000);
  auto qa_ns = [](clockid_t which) -> long long {
    timespec ts{};
    if (clock_gettime(which, &ts) != 0) return -1;
    return ts.tv_sec * 1000000000LL + ts.tv_nsec;
  };
  const int qa_saved = errno;
  const long long qa_wall = qa_spawn ? qa_ns(CLOCK_MONOTONIC) : -1;
  const long long qa_cpu = qa_spawn ? qa_ns(CLOCK_THREAD_CPUTIME_ID) : -1;
  errno = qa_saved;
""" + first)
    text = text.replace(last, """
  if (qa_spawn) {
    const int saved = errno;
    const long long cpu = qa_ns(CLOCK_THREAD_CPUTIME_ID);
    const long long wall = qa_ns(CLOCK_MONOTONIC);
    int slots = 0;
    for (int fd = 0; fd < 1024; ++fd)
      if (!keep[fd] && fd != kLogFd) ++slots;
    logf("qa.spawn %lld %d %lld %lld",
         qa_ns(CLOCK_REALTIME) / 1000000LL, slots,
         qa_cpu < 0 || cpu < qa_cpu ? -1LL : cpu - qa_cpu,
         qa_wall < 0 || wall < qa_wall ? -1LL : wall - qa_wall);
    errno = saved;
  }
""" + last)
    proc.write_text(text)


manifest = {"base": run("git", "rev-parse", "HEAD"), "results": {}}
assert manifest["base"] == "72d455fa2989066a81b62ea94349eeaeaab1c8dd"
for name in ["A", "3034", "3112", "3161"]:
    assert not run("git", "diff", "--name-only")
    files = ["kernel/" + p for p in ("ipc.cpp", "proc.cpp", "shm.cpp", "shm.h", "bsd_net.cpp", "trap.h")]
    blobs = {}
    if name != "A":
        delta = qa / ("p" + name + ".diff")
        blobs = {f: (a,b) for f,a,b in re.findall(
            r"diff --git a/([\w./]+) b/\1\nindex ([0-9a-f]{40})\.\.([0-9a-f]{40}) 100644", delta.read_text())}
        assert blobs and all(f in files and run("git", "hash-object", f) == a for f,(a,b) in blobs.items())
        run("git", "apply", "--whitespace=error", delta)
        assert set(run("git", "diff", "--name-only").splitlines()) == set(blobs)
        assert all(run("git", "hash-object", f) == b for f,(a,b) in blobs.items())
        run("git", "apply", "-R", delta)
        assert not run("git", "diff", "--name-only")
    instrument()
    control = {f: run("git", "hash-object", f) for f in files}
    if name == "A":
        manifest["control_blobs"] = control
    else:
        assert control == manifest["control_blobs"]
        # Apply to pristine source, then add the same prefix/suffix around the measured region.
        run("git", "restore", "--worktree", "--", *files)
        run("git", "apply", "--whitespace=error", delta)
        instrument()
    src_blobs = {f: run("git", "hash-object", f) for f in files}
    assert {f for f in files if src_blobs[f] != control[f]} == set(blobs)
    sp.run(["scripts/build.sh"], cwd=src, check=True)
    kernel = out / (name + ".so")
    kernel.write_bytes((src / "build/android/ikernel").read_bytes())
    manifest["results"][name] = {"kernel": digest(kernel), "sources": src_blobs, "delta": blobs}
    run("git", "restore", "--worktree", "--", *files)
assert len(set(r["kernel"] for r in manifest["results"].values())) == 4
(out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
print(json.dumps(manifest, indent=2))
