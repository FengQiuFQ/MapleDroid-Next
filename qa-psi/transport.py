# SPDX-License-Identifier: GPL-3.0-or-later
"""Bounded shell -T transport; ready-2 retains package/UID/exe ownership checks."""
from pathlib import Path
import queue
import shlex
import subprocess
import sys
import threading
import time

HERE = Path(__file__).resolve().parent
REF = HERE.parent / "ready-2"
if not REF.is_dir():
    REF = HERE.parent / "qa-ready2"
sys.path.insert(0, str(REF))
import sampler as ready
from protocol import Invalid
import psi


class Client(ready.Client):
    def _run(self, command, data=None, timeout=8, limit=2_000_000):
        if command[0] == "exec-out":
            command = ["shell", "-T", *command[1:]]
        elif command[0] == "shell" and command[1:2] != ["-T"]:
            command = ["shell", "-T", *command[1:]]
        until = min(self.deadline, time.monotonic() + timeout)
        self._check()
        process = None
        try:
            process = subprocess.Popen([self.args.adb, "-s", self.args.serial, *command],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            chunks = queue.Queue(maxsize=16)
            cancelled = threading.Event()
            def send(part):
                while not cancelled.is_set():
                    try:
                        chunks.put(part, timeout=0.05)
                        return
                    except queue.Full:
                        pass
            def reader():
                try:
                    while not cancelled.is_set():
                        part = process.stdout.read1(16384)
                        send(part)
                        if not part:
                            break
                except (OSError, ValueError):
                    send(None)
                finally:
                    process.stdout.close()
            def writer():
                try:
                    process.stdin.write(data or b"")
                except (OSError, ValueError):
                    pass
                finally:
                    try:
                        process.stdin.close()
                    except (OSError, ValueError):
                        pass
            threading.Thread(target=reader, daemon=True).start()
            threading.Thread(target=writer, daemon=True).start()
            output, eof = bytearray(), False
            while not eof or process.poll() is None:
                self._check()
                if time.monotonic() >= until:
                    raise Invalid("adb_timeout")
                try:
                    part = chunks.get(timeout=min(0.05, max(0.001, until - time.monotonic())))
                except queue.Empty:
                    continue
                if part is None:
                    raise Invalid("adb_transport")
                if not part:
                    eof = True
                output.extend(part)
                if len(output) > limit:
                    raise Invalid("output_limit")
            if process.returncode:
                raise Invalid("device_action_failed")
            self.calls += 1
            return bytes(output)
        except OSError:
            raise Invalid("adb_transport") from None
        finally:
            if process is not None:
                cancelled.set()
            if process is not None and process.poll() is None:
                try:
                    process.kill(); process.wait(timeout=0.5)
                except (OSError, subprocess.TimeoutExpired):
                    pass

    def _check(self):
        if not getattr(self, "cleaning", False) and (Path(self.args.out) / "STOP").exists():
            raise Invalid("operator_abort")
        if time.monotonic() >= self.deadline:
            raise Invalid("hard_deadline")

    def execute(self, command, data=None, timeout=8):
        output = self._run(command, data, timeout)
        try:
            return output.decode("ascii").replace("\r\r\n", "\n").replace("\r\n", "\n")
        except UnicodeDecodeError:
            raise Invalid("non_numeric_transport") from None

    def cpu(self):
        raise Invalid("uid_cpu_not_collected_in_psi_only_adapter")

    def pressure(self):
        # No -a, atrace, ftrace, process stats, memory stats or direct proc fallback.
        command = "test \"$(id -u)\" = 2000 && timeout -s KILL 16 perfetto --txt -c - -o - 2>/dev/null"
        try:
            output = self._run(["shell", "-T", command], psi.CONFIG, timeout=18, limit=psi.MAX_BYTES)
        except Invalid as exc:
            if str(exc) in ("operator_abort", "hard_deadline"):
                raise
            return psi.missing("perfetto_" + str(exc))
        return psi.observe(output)

    def _bridge(self, arm):
        ready.validate_session(self.state["session"], self.state["token"])
        if arm not in ready.HASHES:
            raise Invalid("bridge_arm")
        return "/data/local/tmp/engfeyn-psi-" + self.state["token"] + "-" + arm

    def _save(self):
        ready.dump(Path(self.args.out) / "state.json", self.state)

    def remove_bridge(self, arm):
        bridge = self._bridge(arm)
        body = ('set -eu; test "$(id -u)" = 2000; B=' + shlex.quote(bridge) +
            '; if [ ! -e "$B" ] && [ ! -L "$B" ]; then exit; fi; '
            'test ! -L "$B"; test "$(realpath "$B")" = "$B"; '
            'test "$(cat "$B/owner")" = ' + shlex.quote(self.state["token"]) +
            '; rm -f -- "$B/kernel"; test "$(ls -A "$B")" = owner; rm -- "$B/owner"; rmdir -- "$B"')
        self.execute(["shell", "-T", body])
        pending = self.state.setdefault("bridges", [])
        if arm in pending:
            pending.remove(arm)
        self._save()

    def upload(self, arm):
        bridge = self._bridge(arm)
        s = self.state
        # Record before mkdir: recovery can also handle an absent bridge after interruption.
        s.setdefault("bridges", []).append(arm); self._save()
        body = ('set -eu; test "$(id -u)" = 2000; umask 077; B=' + shlex.quote(bridge) +
                '; mkdir "$B"; printf "%s\\n" ' + shlex.quote(s["token"]) +
                ' > "$B/owner"; chmod 711 "$B"')
        self.execute(["shell", "-T", body])
        try:
            path = ready.LIVE / "kernels" / arm / "libikernel.so"
            self.execute(["push", str(path), bridge + "/kernel"], timeout=35)
            self.execute(["shell", "-T", "chmod 644 " + shlex.quote(bridge + "/kernel")])
            stage = "/data/user/0/dev.idroid.panel/files/dev/engfeyn-ready2-" + s["session"]
            body = ('set -eu; umask 077; T=' + shlex.quote(stage) +
                '; test ! -L "$T"; test "$(realpath "$T")" = "$T"; '
                'test "$(cat "$T/owner")" = ' + shlex.quote(f'{s["token"]} {s["uid"]}') +
                '; mkdir "$T/bin/' + arm + '"; cp ' + shlex.quote(bridge + "/kernel") +
                ' "$T/bin/' + arm + '/libikernel.so"; printf "UPLOADED\\n"')
            if self.execute(["shell", "-T", "run-as dev.idroid.panel timeout -s KILL 12 sh -s"],
                            body.encode("ascii"), timeout=14) != "UPLOADED\n":
                raise Invalid("stage_upload")
            if self.script("verify", arm) != "VERIFY ok\n":
                raise Invalid("stage_kernel_hash")
        finally:
            old, self.cleaning = self.deadline, True
            self.deadline = time.monotonic() + 12
            try:
                self.remove_bridge(arm)
            finally:
                self.deadline, self.cleaning = old, False

    def stop(self, arm, trial):
        old = getattr(self, "cleaning", False)
        self.cleaning = True
        try:
            return super().stop(arm, trial)
        finally:
            self.cleaning = old

    def finish(self):
        # Terminal cleanup also includes ready-2's following identity recheck.
        self.cleaning = True
        for arm in tuple(self.state.get("bridges", [])):
            self.remove_bridge(arm)
        return super().finish()
