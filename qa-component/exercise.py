# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
from subprocess import check_output, run
from tempfile import TemporaryDirectory

qa = Path(__file__).parent
p = Path("kernel/proc.cpp")
h = Path("kernel/proc.h").read_text()
fixture = (qa / "pressure.cpp.in").read_text()
for candidate, expected in enumerate(("0b2ecfbb24101a029fdf1dfecba8182bf91ffe7f",
                                      "3f03e62b96dd23215ff0a37e1225b74ccbd2a128")):
    if candidate:
        run(["git", "apply", qa / "p3046.diff"], check=True)
    assert check_output(["git","hash-object",p], text=True).strip() == expected
    src = p.read_text()
    scan = src[src.index("bool is_protected_daemon("):src.index("// Copies a NUL-terminated guest path", src.index("void shed_under_pressure()"))]
    for old, new in [('::kill(', 'mock_signal('), ('fopen("/proc/meminfo", "re")', 'sample_file()'),
                     ('std::chrono::steady_clock::now()', 'fake_now()'), ('logf("ikernel:', 'mock_log("ikernel:')]:
        assert scan.count(old) == 1
        scan = scan.replace(old, new)
    assert "kill(" not in scan and "fopen(" not in scan
    for name in ["MemoryPressure", "ShedLevels"]:
        pos = h.index("struct " + name + " {")
        fixture = fixture.replace("@" + name + "@", h[pos:h.index("\n};",pos)+3])
    with TemporaryDirectory() as d:
        unit = Path(d)/"test.cpp"
        unit.write_text(fixture.replace("@SCAN@", scan + "\n} // namespace"))
        exe = Path(d)/"run"
        run(["g++","-std=c++20","-pthread","-O2","-Wall","-Werror",f"-DCANDIDATE={candidate}",unit,"-o",exe], check=True)
        run([exe], check=True, timeout=8)
