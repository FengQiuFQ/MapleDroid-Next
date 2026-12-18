# SPDX-License-Identifier: GPL-3.0-or-later
"""Actions only: reuse four old kernels verbatim; build only two new IPC kernels."""
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess as sp
import zipfile

QA = Path(__file__).resolve().parent
ROOT = QA.parent
TMP = Path(os.environ["RUNNER_TEMP"])
BASE = "72d455fa2989066a81b62ea94349eeaeaab1c8dd"
OUT = ROOT / "live-kernels"
OUT.mkdir()
LIB = "lib/arm64-v8a/libikernel.so"
FLAGS = ["-std=gnu++20","-O2","-fno-exceptions","-fno-rtti","-pthread",
         "-ffunction-sections","-fdata-sections","-Wl,--gc-sections"]


def sha(data): return hashlib.sha256(data).hexdigest()


def execute(argv, cwd):
    sp.run(list(map(str,argv)),cwd=cwd,check=True)


def check_elf(data):
    if data[:7] != b"\x7fELF\x02\x01\x01": raise ValueError("not ELF64 LE")
    kind, machine = struct.unpack_from("<HH",data,16)
    phoff = struct.unpack_from("<Q",data,32)[0]
    size, count = struct.unpack_from("<HH",data,54)
    headers = [struct.unpack_from("<IIQQQQQQ",data,phoff+i*size) for i in range(count)]
    if kind != 2 or machine != 183 or any(h[0]==3 for h in headers):
        raise ValueError("kernel must be static AArch64 ET_EXEC without PT_INTERP")
    loads = [h for h in headers if h[0]==1]
    if not loads or any(h[7]<16384 for h in loads): raise ValueError("LOAD alignment")
    return {"type":"ET_EXEC","machine":"AArch64","interpreter":False,
            "min_load_align":min(h[7] for h in loads),"loads":len(loads),"bytes":len(data)}


def main():
    if os.environ.get("GITHUB_ACTIONS") != "true":
        raise SystemExit("Actions only")
    old = TMP / "original-artifact.zip"
    if sha(old.read_bytes()) != "b17a8cd916adda957deb82d28d5452934585157e21429ff0447b3b0fcef9aba3":
        raise ValueError("old artifact digest")
    result = {"base":BASE,"old_run":50229728217,"old_head":"461d637baea8ce75841780c090a0ba83e623db5a",
              "old_artifact":17196899231,"old_archive_sha256":sha(old.read_bytes()),
              "kernel_rebuilds":2,"reused_kernels":4,"new_ndk":os.environ["NDK_VER"],
              "no_device_operations":True,"results":{},"regressions":{}}
    with zipfile.ZipFile(old) as archive:
        manifest_bytes = archive.read("manifest.json")
        manifest = json.loads(manifest_bytes)
        if manifest["base"] != BASE: raise ValueError("old base")
        (OUT / "old-manifest.json").write_bytes(manifest_bytes)
        for label in ("A","3047","A-observe","3047-observe"):
            apk = archive.read(f"device-{label}.apk")
            expected = manifest["results"][label]
            if sha(apk) != expected["apk"]: raise ValueError("old APK hash")
            with zipfile.ZipFile(io.BytesIO(apk)) as z:
                data = z.read(LIB)
            if sha(data) != expected["kernel"]: raise ValueError("old kernel hash")
            dest = OUT / label / "libikernel.so"
            dest.parent.mkdir(); dest.write_bytes(data); dest.chmod(0o755)
            result["results"][label] = {"kernel":sha(data),"from_apk":expected["apk"],
                "source_base":BASE,"instrumented":expected["instrumented"],"reused_verbatim":True,
                "elf":check_elf(data)}
    # Match the old producer's absolute worktree name as well as its source/NDK.
    src = TMP / "engfeyn-apk"
    execute(["git","worktree","add","--detach",src,BASE],ROOT)
    for label in ("3054","3055"):
        patch = QA / f"p{label}.diff"
        before = sp.check_output(["git","hash-object","kernel/ipc.cpp"],cwd=src).decode().strip()
        execute(["git","apply","--check",patch],src)
        execute(["git","apply","--whitespace=error",patch],src)
        changed = sp.check_output(["git","diff","--name-only"],cwd=src).decode().splitlines()
        if set(changed)!={"kernel/ipc.cpp","tests/host/msgtest.cpp"}: raise ValueError("unexpected IPC delta")
        execute(["git","apply","--reverse","--check",patch],src)
        execute(["scripts/build.sh"],src)
        data=(src/"build/android/ikernel").read_bytes()
        dest=OUT/label/"libikernel.so";dest.parent.mkdir();dest.write_bytes(data);dest.chmod(0o755)
        result["results"][label]={"kernel":sha(data),"source_base":BASE,"instrumented":False,
            "reused_verbatim":False,"old_ipc_blob":before,
            "new_ipc_blob":sp.check_output(["git","hash-object","kernel/ipc.cpp"],cwd=src).decode().strip(),
            "patch_sha256":sha(patch.read_bytes()),"elf":check_elf(data)}
        result["regressions"][label]="same-source msgtest is checked in the native ARM64 regression job"
        execute(["git","restore","--worktree","--","kernel/ipc.cpp","tests/host/msgtest.cpp"],src)
    if len({x["kernel"] for x in result["results"].values()}) != 6: raise ValueError("kernel uniqueness")
    result["ipc_three_arms"]={"A":"reused raw baseline","3054":"A + read-only key lock only",
                               "3055":"A + empty-deferred-batch guard only"}
    result["hot_path_new_clocks_or_logs_in_raw_arms"]=0
    (OUT/"manifest.json").write_text(json.dumps(result,indent=2)+"\n")
    print(json.dumps(result,indent=2))


if __name__ == "__main__": main()
