# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions-only real PSI wire/config check with a pinned public Linux prebuilt."""
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import urllib.request

import psi

URL = "https://commondatastorage.googleapis.com/perfetto-luci-artifacts/v59.1/linux-amd64/tracebox"
SHA256 = "e017b1496d2ce588b97ddebcfc240f62dbf40c0ab65f596af4dd0a5fdf55a352"


def main():
    data = urllib.request.urlopen(URL, timeout=45).read(4_000_000)
    if len(data) != 3865232 or hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError("public prebuilt hash/size differs")
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "tracebox"; path.write_bytes(data); path.chmod(0o700)
        # Own auto-started services and sockets, no system service or other source.
        output = subprocess.run([str(path), "--txt", "-c", "-", "-o", "-"], input=psi.CONFIG,
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=22)
        result = psi.observe(output.stdout) if output.returncode == 0 else psi.missing("cli_nonzero")
    receipt = {"environment": "github_actions_linux_not_android", "prebuilt_version": "59.1",
               "prebuilt_sha256": SHA256, "result": result}
    Path("cloud-perfetto.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    if result["status"] != "measured":
        raise ValueError("real PSI configuration/wire check: " + result.get("reason", "missing"))
    print("Real Linux PSI config/wire check passed; Android permissions remain untested.")


if __name__ == "__main__":
    main()
