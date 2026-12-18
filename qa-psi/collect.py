# SPDX-License-Identifier: GPL-3.0-or-later
"""Carson-only ready-2 coverage with shell -T and an optional public PSI guard."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

from transport import Client, ready
from protocol import Invalid


class Sampler(ready.Sampler):
    def __init__(self, args, client_class=Client, **kwargs):
        super().__init__(args, client_class=client_class, **kwargs)

    def one(self, arm, index, common):
        self.check(); self.client.idle()
        expected = {"uid": self.state["uid"], "libdir": self.state["libdir"]}
        if self.client.identity() != expected:
            raise Invalid("identity_changed")
        pre = self.client.meta()
        if pre["focus"] != "launcher" or pre["thermal"] is None or pre["thermal"] > self.args.max_thermal:
            raise Invalid("preflight_state")
        pressure = self.client.pressure()
        ready.dump(self.out / f"pressure-{index:02d}.json", pressure)
        self.check()
        after = self.client.meta()
        if after["focus"] != "launcher" or after["thermal"] != pre["thermal"]:
            raise Invalid("preflight_changed_during_psi")
        if pressure["status"] != "measured":
            if not self.args.allow_missing_psi_for_coverage:
                raise Invalid("psi_missing_coverage_opt_in_required")
        elif pressure["stall_percent"]["memory_full"] >= self.args.max_pre_memory_full_pct:
            raise Invalid("pre_memory_pressure_measured_window")
        if self.client.identity() != expected or self.client.config() != common:
            raise Invalid("identity_or_host_changed")
        workload = {"name": "fresh-launchd-fixed-window", "seconds": 60, "interval": 5,
                    "frames": 12, "home_settled_seconds": 8, "display": "1170x2574@3",
                    "requested_hz": 120, "gpu_driver": "system", "kernel_source": ready.BASE}
        workload["digest"] = hashlib.sha256(json.dumps(workload, sort_keys=True).encode()).hexdigest()
        record = {"schema": 1, "type": "trial", "index": index, "arm": arm, "topic": "3047",
                  "mode": "coverage", "evidence_class": "coverage_only", "formal_performance_evidence": False,
                  "cpu_ms": None, "cpu_status": "not_collected_public_psi_only",
                  "psi_preflight": pressure, "pre": pre, "workload": workload, "frames": [],
                  "base": ready.BASE, "kernel_sha256": ready.HASHES[arm],
                  "official_apk_sha256": self.args.official_apk_sha, "host_sha256": common["libgpuhost.so"],
                  "relay_sha256": common["libidroidrelay.so"], "complete": False, "stopped": False}
        path = self.out / f"trial-{index:02d}-{arm}.json"
        ready.dump(path, record)
        self.state["active"] = {"arm": arm, "trial": str(index)}; self.save_state()
        with (self.out / f"frames-{index:02d}.jsonl").open("x", encoding="utf-8") as frames:
            try:
                self.check(); self.client.host(arm, index); self.check()
                started = self.clock()
                self.client.kernel(arm, index); self.check()
                self.client.attach(arm, index); self.check()
                home = None
                for number in range(1, 13):
                    self.wait(started + number * 5)
                    if self.clock() - started - number * 5 > self.args.max_late:
                        raise Invalid("sampling_late")
                    frame = {"index": number, "pulse": self.client.pulse(arm, index), "meta": self.client.meta()}
                    frame["host_elapsed_ms"] = round((self.clock() - started) * 1000, 3)
                    if frame["meta"]["focus"] != "app":
                        raise Invalid("focus_lost")
                    if frame["meta"]["thermal"] != pre["thermal"]:
                        raise Invalid("thermal_changed")
                    if frame["pulse"]["fresh_home"] and home is None:
                        home = self.clock()
                    if home is not None and not frame["pulse"]["fresh_home"]:
                        raise Invalid("home_marker_regressed")
                    record["frames"].append(frame)
                    frames.write(json.dumps(frame) + "\n"); frames.flush(); ready.dump(path, record)
                self.check()
                record["window_elapsed_ms"] = round((self.clock() - started) * 1000, 3)
                if record["window_elapsed_ms"] > (60 + self.args.max_late + 3) * 1000:
                    raise Invalid("window_duration_mismatch")
                if home is None or self.clock() - home < 8:
                    raise Invalid("home_not_settled")
                record["first_fresh_home_observed_ms"] = round((home - started) * 1000, 3)
                record["verified_kernel_inventory"] = self.client.inventory(arm, index)
                if record["verified_kernel_inventory"] != record["frames"][-1]["pulse"]["kernels"]:
                    raise Invalid("kernel_inventory_changed")
                record["coverage"] = self.client.coverage(arm, index)
                if record["coverage"].get("sampled", {}).get("fok", 0) < self.args.minimum_fok:
                    raise Invalid("no_main_sample_or_insufficient_fok")
                record["complete"] = True
            except (Invalid, OSError, KeyboardInterrupt) as exc:
                record["gap"] = str(exc) if isinstance(exc, Invalid) else "interrupted" if isinstance(exc, KeyboardInterrupt) else "local_io"
                frames.write(json.dumps({"type": "gap", "reason": record["gap"],
                    "complete_frames_retained": len(record["frames"]),
                    "no_complete_frame": not record["frames"]}) + "\n"); frames.flush()
                raise
            finally:
                old = self.client.deadline; self.client.deadline = self.clock() + 25
                try:
                    self.client.stop(arm, index); record["stopped"] = True; self.state["active"] = None
                except (Invalid, OSError):
                    record["cleanup_pending"] = True
                self.client.deadline = old
                ready.dump(path, record); self.save_state()
        if not record["stopped"]:
            raise Invalid("cleanup_pending")
        return record

    def collect(self):
        code = super().collect()
        path = self.out / "summary.json"
        summary = json.loads(path.read_text(encoding="utf-8"))
        summary.update(evidence_class="coverage_only", formal_performance_evidence=False,
                       cpu_ms=None, cpu_status="not_collected_public_psi_only",
                       psi_guard="measured_counter_window_not_avg10",
                       missing_psi_opt_in=self.args.allow_missing_psi_for_coverage)
        if self.state.get("bridges"):
            summary["cleanup_pending"] = True; code = 2
        ready.dump(path, summary)
        return code


def recover(args):
    out = Path(args.out)
    state = json.loads((out / "state.json").read_text(encoding="utf-8"))
    ready.validate_session(state["session"], state["token"])
    if state["selector_sha256"] != hashlib.sha256(args.serial.encode()).hexdigest() or state["official_apk_sha256"] != args.official_apk_sha:
        raise Invalid("recovery_identity")
    client = Client(args, state)
    client.cleaning = True
    expected = {"uid": state["uid"], "libdir": state["libdir"]}
    if client.identity() != expected:
        raise Invalid("identity_changed")
    if state.get("active"):
        arm, trial = state["active"]["arm"], state["active"]["trial"]
        if arm not in ("A-observe", "3047-observe") or not re.fullmatch(r"[0-9]+", trial):
            raise Invalid("recovery_state")
        client.stop(arm, trial); state["active"] = None
        client.cleaning = True
    client.finish()
    client.cleaning = True
    if client.identity() != expected:
        raise Invalid("identity_changed")
    state["stage_removed"] = True; ready.dump(out / "state.json", state)
    ready.dump(out / "recovery.json", {"stage_removed": True, "official_hash_unchanged": True,
                                       "bridges_remaining": state.get("bridges", [])})
    return 0


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    subs = p.add_subparsers(dest="command", required=True)
    for command in ("collect", "recover"):
        a = subs.add_parser(command)
        a.add_argument("--operator", choices=["Carson"], required=True)
        a.add_argument("--execute", action="store_true", required=True)
        a.add_argument("--serial", required=True); a.add_argument("--adb", default="adb")
        a.add_argument("--out", required=True); a.add_argument("--deadline", type=float, default=900)
        a.add_argument("--official-apk-sha", default=ready.APK, choices=[ready.APK])
        if command == "collect":
            a.add_argument("--session", required=True)
            a.add_argument("--order", choices=["ABBA", "BAAB"], default="ABBA")
            a.add_argument("--allow-missing-psi-for-coverage", action="store_true")
    a = subs.add_parser("abort"); a.add_argument("--out", required=True)
    args = p.parse_args(argv)
    try:
        if args.command == "abort":
            if not (Path(args.out) / "state.json").is_file():
                raise Invalid("unknown_session")
            (Path(args.out) / "STOP").touch(); return 0
        if not 1 <= args.deadline <= 1800:
            raise Invalid("invalid_deadline")
        if args.command == "recover":
            return recover(args)
        ready.validate_session(args.session)
        args.topic, args.mode, args.minimum_fok = "3047", "coverage", 16
        args.max_thermal, args.max_late, args.max_pre_memory_full_pct = 2, 2, 3
        return Sampler(args).collect()
    except (Invalid, OSError, ValueError, KeyError):
        print("Stopped: inspect numeric records and scoped recovery state.", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
