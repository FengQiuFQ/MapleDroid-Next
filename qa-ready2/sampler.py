# SPDX-License-Identifier: GPL-3.0-or-later
"""Carson's opt-in device sampler. Importing this module never starts adb."""
import argparse
import hashlib
import json
from pathlib import Path
import queue
import re
import shlex
import subprocess
import sys
import threading
import time
import uuid

from protocol import Invalid, cpu_delta, cpu_frame, coverage, meta_frame, pulse_frame

HERE = Path(__file__).resolve().parent
LIVE = HERE.parent / "next-live"
BASE = "72d455fa2989066a81b62ea94349eeaeaab1c8dd"
APK = "fe09ed677e39ade857a7fcdc4a50fac3e3dc64bb1caf2463c54512341d35998c"
HASHES = {
    "A": "311282f0d42ab554de28c6c2a177fb58eadeed1e1887c5fef2cd11839207948c",
    "3047": "0523b9b3a6cffaa2042ceca652f34582485361bb131b85e5e8872f9a27d06ddd",
    "A-observe": "4aa5668e6e4db71a3926a25577e39e3bf12ff80a6423ab0fe8240f94d2e1e772",
    "3047-observe": "4d52b86ed29caffb94376823d19af656268a69afa13d4c12339d719f00e4c590",
    "3054": "0a9d1acf3a650a82191157070656164f89dba6265be1623598339e41cf9de7fc",
    "3055": "b60af5e06a42d6ec10f5c7479b129d9cf1c0c8e02b08a76a30812639861b761d",
}


def dump(path, value):
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(json.dumps(value, sort_keys=True, indent=2) + "\n", encoding="utf-8")
    temporary.replace(path)


def schedule(topic, mode, order):
    if mode == "coverage" and topic != "3047":
        raise Invalid("ipc_has_no_reused_branch_probe")
    a, b = ("A-observe", "3047-observe") if mode == "coverage" else ("A", topic)
    return ([] if mode == "coverage" else [a, a]) + [{"A": a, "B": b}[x] for x in order]


def verify_local(arms):
    manifest = json.loads((LIVE / "kernels/manifest.json").read_text(encoding="utf-8"))
    if manifest["base"] != BASE:
        raise Invalid("kernel_base")
    for arm in set(arms):
        path = LIVE / "kernels" / arm / "libikernel.so"
        data = path.read_bytes()
        if hashlib.sha256(data).hexdigest() != HASHES[arm] or manifest["results"][arm]["kernel"] != HASHES[arm]:
            raise Invalid("local_kernel_hash")
        if data[:7] != b"\x7fELF\x02\x01\x01":
            raise Invalid("local_kernel_elf")


class Client:
    def __init__(self, args, state):
        self.args, self.state = args, state
        self.deadline = time.monotonic() + args.deadline
        self.calls = 0

    def execute(self, command, data=None, timeout=8):
        remaining = self.deadline - time.monotonic()
        if remaining <= 0:
            raise Invalid("hard_deadline")
        process = None
        try:
            process = subprocess.Popen([self.args.adb, "-s", self.args.serial, *command], stdin=subprocess.PIPE,
                                       stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            result = queue.Queue(maxsize=1)
            def communicate():
                try:
                    result.put(process.communicate(input=data)[0])
                except (OSError, ValueError):
                    result.put(None)
            # Neither an inherited stdout pipe nor a blocked stdin joins this thread.
            threading.Thread(target=communicate, daemon=True).start()
            try:
                output = result.get(timeout=min(timeout, remaining))
            except queue.Empty:
                raise Invalid("adb_timeout") from None
            self.calls += 1
            if process.returncode or output is None:
                raise Invalid("device_action_failed")
            if len(output) > 2_000_000:
                raise Invalid("output_limit")
            try:
                return output.decode("ascii")
            except UnicodeDecodeError:
                raise Invalid("non_numeric_transport") from None
        except OSError:
            raise Invalid("adb_transport") from None
        finally:
            if process is not None and process.poll() is None:
                try:
                    process.kill()
                    process.wait(timeout=0.5)
                except (OSError, subprocess.TimeoutExpired):
                    pass

    def script(self, action, arm="A", trial="0", seconds=6):
        s = self.state
        args = [action, s["session"], s["token"], str(s.get("uid", 0)), arm, str(trial),
                HASHES[arm], s.get("libdir", "/data/app/unknown/dev.idroid.panel-unknown/lib/arm64")]
        shell = action in ("identity", "meta")
        argv = ([] if shell else ["run-as", "dev.idroid.panel"]) + ["timeout", "-s", "KILL", str(seconds), "sh", "-s", "--", *args]
        return self.execute(["exec-out", " ".join(map(shlex.quote, argv))],
                            (HERE / "device.sh").read_bytes(), timeout=seconds + 2)

    def identity(self):
        text = self.script("identity")
        match = re.fullmatch(r"I ([0-9]+) ([a-f0-9]{64}) (/data/app/[-a-zA-Z0-9=_~]+/dev[.]idroid[.]panel-[-a-zA-Z0-9=_~]+/lib/arm64)\n", text)
        if not match or match[2] != self.args.official_apk_sha:
            raise Invalid("official_identity")
        return {"uid": int(match[1]), "libdir": match[3]}

    def idle(self):
        if self.script("idle") != "IDLE 0\n":
            raise Invalid("uid_busy")

    def meta(self):
        return meta_frame(self.script("meta"))

    def cpu(self):
        source = (HERE / "cpu-boundary.sh").read_bytes()
        return cpu_frame(self.execute(["exec-out", "timeout -s KILL 6 sh -s"], source))

    def init(self):
        if self.script("init") != "INIT ok\n":
            raise Invalid("init_ack")

    def upload(self, arm):
        s = self.state
        stage = "/data/user/0/dev.idroid.panel/files/dev/engfeyn-ready2-" + s["session"]
        # Fixed grammar inputs; verify the owned stage before streaming an ELF.
        body = ("set -eu; umask 077; T=" + shlex.quote(stage) +
                "; test ! -L \"$T\"; test \"$(realpath \"$T\")\" = \"$T\"; "
                "test \"$(cat \"$T/owner\")\" = " + shlex.quote(f'{s["token"]} {s["uid"]}') +
                "; mkdir \"$T/bin/" + arm + "\"; cat > \"$T/bin/" + arm + "/libikernel.so\"; printf 'UPLOADED\\n'")
        command = "run-as dev.idroid.panel timeout -s KILL 40 sh -c " + shlex.quote(body)
        text = self.execute(["exec-out", command], (LIVE / "kernels" / arm / "libikernel.so").read_bytes(), timeout=42)
        if text != "UPLOADED\n" or self.script("verify", arm) != "VERIFY ok\n":
            raise Invalid("stage_kernel_hash")

    def config(self):
        lines = self.script("config").splitlines()
        pattern = r"(libgpuhost[.]so|libidroidrelay[.]so) ([a-f0-9]{64})"
        found = [re.fullmatch(pattern, line) for line in lines]
        if len(found) != 2 or not all(found):
            raise Invalid("host_hashes")
        result = {m[1]: m[2] for m in found}
        if len(result) != 2:
            raise Invalid("host_hashes")
        return result

    def host(self, arm, trial):
        if self.script("host", arm, trial, seconds=8) != "HOST ready\n":
            raise Invalid("host_ack")

    def kernel(self, arm, trial):
        if self.script("kernel", arm, trial, seconds=8) != "KERNEL ready\n":
            raise Invalid("kernel_ack")

    def attach(self, arm, trial):
        self.execute(["shell", "am start -W -n dev.idroid.panel/.MainActivity -a android.intent.action.MAIN -c android.intent.category.LAUNCHER >/dev/null"], timeout=8)
        if self.script("app-id", arm, trial) != "APP tracked\n":
            raise Invalid("attach_ack")

    def pulse(self, arm, trial):
        return pulse_frame(self.script("pulse", arm, trial))

    def inventory(self, arm, trial):
        match = re.fullmatch(r"INVENTORY ([0-9]+) ([0-9]+)\n", self.script("inventory", arm, trial, seconds=10))
        if not match or int(match[2]) != 0:
            raise Invalid("foreign_or_missing_kernel_inventory")
        return int(match[1])

    def coverage(self, arm, trial):
        return coverage(self.script("coverage", arm, trial), arm, self.args.minimum_fok)

    def stop(self, arm, trial):
        if self.script("stop", arm, trial, seconds=12) != "STOP 0\n":
            raise Invalid("cleanup_not_idle")

    def finish(self):
        if self.script("finish", seconds=12) not in ("FINISH removed\n", "FINISH absent\n"):
            raise Invalid("finish_ack")


class Sampler:
    def __init__(self, args, client_class=Client, clock=time.monotonic, sleep=time.sleep):
        self.args, self.clock, self.sleep = args, clock, sleep
        self.out = Path(args.out)
        self.state = {"session": args.session, "token": uuid.uuid4().hex[:24],
                      "selector_sha256": hashlib.sha256(args.serial.encode()).hexdigest(),
                      "official_apk_sha256": args.official_apk_sha, "active": None}
        self.client = client_class(args, self.state)
        self.cleaned = False

    def save_state(self):
        dump(self.out / "state.json", self.state)

    def check(self):
        if (self.out / "STOP").exists():
            raise Invalid("operator_abort")
        if self.clock() >= self.client.deadline:
            raise Invalid("hard_deadline")

    def wait(self, target):
        while self.clock() < target:
            self.check()
            self.sleep(min(0.25, target - self.clock()))

    def one(self, arm, index, common):
        self.check()
        self.client.idle()
        if self.client.identity() != {"uid": self.state["uid"], "libdir": self.state["libdir"]}:
            raise Invalid("identity_changed")
        pre = self.client.meta()
        if pre["focus"] != "launcher" or pre["thermal"] is None or pre["thermal"] > self.args.max_thermal:
            raise Invalid("preflight_state")
        if self.client.config() != common:
            raise Invalid("host_changed")
        record = {"type": "trial", "schema": 1, "index": index, "arm": arm,
                  "topic": self.args.topic, "mode": self.args.mode, "order": self.args.order,
                  "base": BASE, "kernel_sha256": HASHES[arm], "official_apk_sha256": self.args.official_apk_sha,
                  "host_sha256": common["libgpuhost.so"], "relay_sha256": common["libidroidrelay.so"],
                  "pre": pre, "frames": [], "complete": False, "stopped": False}
        workload = {"name": "fresh-launchd-fixed-window", "seconds": self.args.seconds,
                    "interval": self.args.interval, "frames": self.args.seconds // self.args.interval,
                    "home_settled_seconds": 8, "display": "1170x2574@3", "requested_hz": 120,
                    "gpu_driver": "system", "kernel_source": BASE}
        workload["digest"] = hashlib.sha256(json.dumps(workload, sort_keys=True).encode()).hexdigest()
        record["workload"] = workload
        path = self.out / f"trial-{index:02d}-{arm}.json"
        dump(path, record)
        self.state["active"] = {"arm": arm, "trial": str(index)}
        self.save_state()
        started = None
        with (self.out / f"frames-{index:02d}.jsonl").open("x", encoding="utf-8") as frames:
            try:
                self.client.host(arm, index)
                self.check()
                begin = self.client.cpu()
                record["cpu_begin"] = begin
                if self.args.mode == "raw" and begin["source"] == "missing":
                    raise Invalid("cpu_missing")
                if begin.get("memory_psi_full_avg10", 101) > self.args.max_pre_psi:
                    raise Invalid("pre_memory_pressure")
                started = self.clock()
                self.check()
                self.client.kernel(arm, index)
                self.check()
                self.client.attach(arm, index)
                home_observed = None
                for number in range(1, workload["frames"] + 1):
                    self.wait(started + number * self.args.interval)
                    if self.clock() - started - number * self.args.interval > self.args.max_late:
                        raise Invalid("sampling_late")
                    frame = {"index": number, "pulse": self.client.pulse(arm, index), "meta": self.client.meta()}
                    frame["host_elapsed_ms"] = round((self.clock() - started) * 1000, 3)
                    if frame["meta"]["focus"] != "app":
                        raise Invalid("focus_lost")
                    if frame["meta"]["thermal"] != pre["thermal"]:
                        raise Invalid("thermal_changed")
                    if frame["pulse"]["fresh_home"] and home_observed is None:
                        home_observed = self.clock()
                    if home_observed is not None and not frame["pulse"]["fresh_home"]:
                        raise Invalid("home_marker_regressed")
                    record["frames"].append(frame)
                    frames.write(json.dumps(frame) + "\n"); frames.flush()
                    dump(path, record)
                end = self.client.cpu()
                record["cpu_end"] = end
                record["cpu_ms"] = cpu_delta(begin, end) if begin["source"] != "missing" else None
                record["window_elapsed_ms"] = round((self.clock() - started) * 1000, 3)
                if record["window_elapsed_ms"] > (self.args.seconds + self.args.max_late + 3) * 1000:
                    raise Invalid("window_duration_mismatch")
                if home_observed is None or self.clock() - home_observed < 8:
                    raise Invalid("home_not_settled")
                record["first_fresh_home_observed_ms"] = round((home_observed - started) * 1000, 3)
                record["command_counts"] = {"kernel": 1, "attach": 1, "app_id": 1,
                                             "pulse": len(record["frames"]), "meta": len(record["frames"])}
                self.check()
                # Full executable inventory and diagnostic log reads are outside timing.
                record["verified_kernel_inventory"] = self.client.inventory(arm, index)
                if record["verified_kernel_inventory"] != record["frames"][-1]["pulse"]["kernels"]:
                    raise Invalid("kernel_inventory_changed")
                record["coverage"] = self.client.coverage(arm, index) if self.args.mode == "coverage" else coverage("", arm)
                record["complete"] = True
            except (Invalid, OSError, KeyboardInterrupt) as exc:
                record["gap"] = str(exc) if isinstance(exc, Invalid) else "interrupted" if isinstance(exc, KeyboardInterrupt) else "local_io"
                frames.write(json.dumps({"type": "gap", "reason": record["gap"],
                                         "complete_frames_retained": len(record["frames"]),
                                         "no_complete_frame": not record["frames"]}) + "\n"); frames.flush()
                raise
            finally:
                # Always get a separate bounded cleanup budget, even after the main hard deadline.
                prior_deadline = self.client.deadline
                self.client.deadline = self.clock() + 25
                try:
                    self.client.stop(arm, index)
                    record["stopped"] = True
                    self.state["active"] = None
                except (Invalid, OSError):
                    record["cleanup_pending"] = True
                self.client.deadline = prior_deadline
                dump(path, record); self.save_state()
        if not record["stopped"]:
            raise Invalid("cleanup_pending")
        return record

    def collect(self):
        arms = schedule(self.args.topic, self.args.mode, self.args.order)
        verify_local(arms)
        self.out.mkdir(parents=True, exist_ok=False)
        self.save_state()
        attempted_init = False
        records = []
        outcome = {"type": "series", "schema": 1, "topic": self.args.topic, "mode": self.args.mode,
                   "order": self.args.order, "planned_arms": arms, "complete": False}
        try:
            self.state.update(self.client.identity())
            self.save_state()
            self.client.idle()
            if self.client.meta()["focus"] != "launcher":
                raise Invalid("preflight_focus")
            attempted_init = True
            self.client.init()
            for arm in sorted(set(arms)):
                self.check(); self.client.upload(arm)
            common = self.client.config()
            for index, arm in enumerate(arms):
                print(f"sampling {index + 1}/{len(arms)} arm={arm}", flush=True)
                records.append(self.one(arm, index, common))
            outcome["complete"] = True
        except (Invalid, OSError, KeyboardInterrupt) as exc:
            outcome["reason"] = str(exc) if isinstance(exc, Invalid) else "interrupted" if isinstance(exc, KeyboardInterrupt) else "local_io"
        finally:
            self.client.deadline = self.clock() + 35
            if attempted_init and self.state["active"] is None:
                try:
                    self.client.finish()
                    if self.client.identity() != {"uid": self.state["uid"], "libdir": self.state["libdir"]}:
                        raise Invalid("official_identity_changed")
                    self.cleaned = True
                except (Invalid, OSError):
                    outcome["cleanup_pending"] = True
            outcome.update(completed_trials=len(records), stage_removed=self.cleaned)
            dump(self.out / "summary.json", outcome)
            self.state["stage_removed"] = self.cleaned; self.save_state()
        return 0 if outcome["complete"] and self.cleaned else 2


def recover(args):
    out = Path(args.out)
    state = json.loads((out / "state.json").read_text(encoding="utf-8"))
    if state["selector_sha256"] != hashlib.sha256(args.serial.encode()).hexdigest():
        raise Invalid("selector_changed")
    validate_session(state["session"], state["token"])
    if args.official_apk_sha != state["official_apk_sha256"]:
        raise Invalid("official_identity_changed")
    client = Client(args, state)
    if client.identity() != {"uid": state["uid"], "libdir": state["libdir"]}:
        raise Invalid("identity_changed")
    if state.get("active"):
        active = state["active"]
        if active["arm"] not in HASHES or not re.fullmatch(r"[0-9]+", active["trial"]):
            raise Invalid("recovery_state")
        client.stop(active["arm"], active["trial"])
        state["active"] = None
    client.finish()
    if client.identity() != {"uid": state["uid"], "libdir": state["libdir"]}:
        raise Invalid("identity_changed")
    state["stage_removed"] = True
    dump(out / "state.json", state)
    dump(out / "recovery.json", {"stage_removed": True, "official_hash_unchanged": True})
    return 0


def validate_session(session, token="a" * 24):
    if not re.fullmatch(r"[a-z0-9][a-z0-9-]{2,30}", session) or not re.fullmatch(r"[a-f0-9]{24}", token):
        raise Invalid("invalid_session")


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    subs = p.add_subparsers(dest="command", required=True)
    for name in ("collect", "recover"):
        a = subs.add_parser(name)
        a.add_argument("--operator", required=True, choices=["Carson"])
        a.add_argument("--execute", action="store_true", required=True)
        a.add_argument("--serial", required=True)
        a.add_argument("--adb", default="adb")
        a.add_argument("--out", required=True)
        a.add_argument("--official-apk-sha", default=APK)
        a.add_argument("--deadline", type=float, default=900)
        if name == "collect":
            a.add_argument("--session", required=True)
            a.add_argument("--topic", choices=["3047", "3054", "3055"], default="3047")
            a.add_argument("--mode", choices=["raw", "coverage"], default="raw")
            a.add_argument("--order", choices=["ABBA", "BAAB"], default="ABBA")
            a.add_argument("--seconds", type=int, default=60)
            a.add_argument("--interval", type=int, default=5)
            a.add_argument("--minimum-fok", type=int, default=16)
            a.add_argument("--max-thermal", type=int, default=2)
            a.add_argument("--max-pre-psi", type=float, default=3)
            a.add_argument("--max-late", type=float, default=2)
    a = subs.add_parser("abort", help="write only a local stop marker, never adb")
    a.add_argument("--out", required=True)
    args = p.parse_args(argv)
    try:
        if args.command == "abort":
            if not (Path(args.out) / "state.json").is_file():
                raise Invalid("unknown_session")
            (Path(args.out) / "STOP").touch(exist_ok=True)
            return 0
        if not re.fullmatch(r"[a-f0-9]{64}", args.official_apk_sha) or not 1 <= args.deadline <= 1800:
            raise Invalid("invalid_limits")
        if args.command == "recover":
            return recover(args)
        validate_session(args.session)
        if not (30 <= args.seconds <= 90 and 3 <= args.interval <= 10 and args.seconds % args.interval == 0 and
                1 <= args.minimum_fok <= 4096 and 0 <= args.max_thermal <= 2 and 0 <= args.max_pre_psi <= 3 and 0.5 <= args.max_late <= 3):
            raise Invalid("invalid_limits")
        return Sampler(args).collect()
    except (Invalid, OSError, ValueError, KeyError):
        print("Sampler stopped; inspect numeric trial/summary records and recover owned staging if pending.", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
