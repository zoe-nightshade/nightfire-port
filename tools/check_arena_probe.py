"""Exercise the standalone Arena connectivity probe on loopback."""

from __future__ import annotations

import argparse
from contextlib import ExitStack
from pathlib import Path
import re
import select
import signal
import socket
import struct
import subprocess
import tempfile
import threading
import time

from check_localhost_arena import wrong_invitation_token

VERIFY = "ENet: reliable invitation proof verified"
MAGIC = b"NFP\x01"
COOKIE = 0x2112A442


def wait_for(path, process, pattern):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if match := re.search(pattern, path.read_text(), re.MULTILINE):
            return match[1]
        if process.poll() is not None:
            break
        time.sleep(0.02)
    raise RuntimeError(f"Expected {pattern} in {path}")


def launch(resources, args, path):
    with path.open("w") as output:
        process = subprocess.Popen(args, stdout=output, stderr=subprocess.STDOUT)
    resources.callback(stop, process)
    return process


def stop(process):
    if process.poll() is None:
        process.terminate()
    process.wait(timeout=5)


def expect(process, path, message, status=0):
    if process.wait(timeout=15) != status or message not in path.read_text():
        raise RuntimeError(f"Expected {message} and exit {status} in {path}")


class FakeNat:
    """Give each peer a loopback mapping and a different peer-facing source port."""

    def __init__(self, resources):
        def bind():
            sock = resources.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
            sock.bind(("127.0.0.1", 0))
            return sock

        self.public = [(bind(), bind()), (bind(), bind())]
        self.stun = [(bind(), bind()), (bind(), bind())]
        self.local = [set(), set()]
        self.probes = [0, 0]
        self.invalid_sources = 0
        self.inputs = {
            sock: (role, stage, variant)
            for stage, sockets in (("public", self.public), ("stun", self.stun))
            for role, pair in enumerate(sockets)
            for variant, sock in enumerate(pair)
        }
        self.stopped = threading.Event()
        self.worker = threading.Thread(target=self.run)
        self.worker.start()
        resources.callback(self.close)

    def close(self):
        self.stopped.set()
        self.worker.join()

    def args(self, role):
        return [item for sock in self.stun[role] for item in ("--stun", f"127.0.0.1:{sock.getsockname()[1]}")]

    def run(self):
        while not self.stopped.is_set():
            ready, _, _ = select.select(self.inputs, [], [], 0.1)
            for sock in ready:
                packet, source = sock.recvfrom(2048)
                role, stage, variant = self.inputs[sock]
                if stage == "stun":
                    if len(packet) != 20 or packet[:8] != struct.pack("!HHI", 1, 0, COOKIE):
                        continue
                    self.local[role].add(source)
                    mapped = self.public[role][variant].getsockname()[1]
                    attribute = struct.pack("!HHBBHI", 0x0020, 8, 0, 1, mapped ^ (COOKIE >> 16), 0x7f000001 ^ COOKIE)
                    sock.sendto(struct.pack("!HHI", 0x0101, len(attribute), COOKIE) + packet[8:] + attribute, source)
                    continue
                sender = 1 - role
                if source not in self.local[sender]:
                    self.invalid_sources += 1
                    continue
                if len(self.local[role]) != 1:
                    continue
                target = next(iter(self.local[role]))
                egress = self.public[sender][1]
                if packet.startswith(MAGIC):
                    self.probes[sender] += 1
                    if self.probes[sender] == 1:
                        # Drop the first real probe and send a truncated one.
                        egress.sendto(MAGIC, target)
                        continue
                    wrong_token = bytearray(packet)
                    wrong_token[6] ^= 1
                    egress.sendto(wrong_token, target)
                    egress.sendto(packet, target)
                egress.sendto(packet, target)


def verify_direct(exe, logs):
    with ExitStack() as resources:
        host_log = logs / "direct-host.log"
        host = launch(resources, [exe, "host", "--loopback", "--direct", "--timeout", "8"], host_log)
        invitation = wait_for(host_log, host, r"^Host invitation: (\S+)$")
        guest_log = logs / "direct-guest.log"
        guest = launch(resources, [exe, "join", invitation, "--loopback", "--direct", "--timeout", "8"], guest_log)
        expect(host, host_log, VERIFY)
        expect(guest, guest_log, VERIFY)
    print("Verified ordinary one-code ENet connectivity.")


def verify_punch(exe, logs):
    with ExitStack() as resources:
        nat = FakeNat(resources)
        code_file = logs / "return.txt"
        host_log = logs / "punch-host.log"
        host = launch(resources, [exe, "host", "--return-file", code_file, "--timeout", "12", *nat.args(0)], host_log)
        invitation = wait_for(host_log, host, r"^Host invitation: (\S+)$")
        code_file.write_text(wrong_invitation_token(invitation) + "\n")
        wait_for(host_log, host, r"^(Return code rejected: Return code belongs to a different host invitation\.)$")
        guest_log = logs / "punch-guest.log"
        guest = launch(resources, [exe, "join", invitation, "--timeout", "12", *nat.args(1)], guest_log)
        returned = wait_for(guest_log, guest, r"^Return code: (\S+)$")
        time.sleep(0.8)
        code_file.write_text(returned + "\n")
        expect(host, host_log, VERIFY)
        expect(guest, guest_log, VERIFY)
        for role, path in enumerate((host_log, guest_log)):
            report = path.read_text()
            observed = nat.public[1 - role][1].getsockname()[1]
            if ("STUN mappings: differ" not in report or f"observed_peer=127.0.0.1:{observed}" not in report or
                    not re.search(r"rejected=[1-9]\d*", report)):
                raise RuntimeError(f"Missing mapping or rejection diagnostics in {path}")
        if nat.invalid_sources or any(count < 2 for count in nat.probes) or any(len(sources) != 1 for sources in nat.local):
            raise RuntimeError("STUN, probes, and ENet must use the same socket per peer")
    print("Verified delayed exchange, lost and duplicated probes, invalid packets and return code, and ENet on changed source ports.")


def verify_failure(exe, logs):
    with ExitStack() as resources:
        host_log = logs / "waiting-host.log"
        host = launch(resources, [exe, "host", "--return-file", logs / "empty.txt", "--loopback", "--timeout", "8"], host_log)
        invitation = wait_for(host_log, host, r"^Host invitation: (\S+)$")
        guest_log = logs / "timeout-guest.log"
        guest = launch(resources, [exe, "join", invitation, "--loopback", "--timeout", "1"], guest_log)
        expect(guest, guest_log, "No valid peer probes arrived", status=1)
        host.send_signal(signal.SIGINT)
        expect(host, host_log, "Arena probe was cancelled", status=130)
    print("Verified timeout during punching and cancellation during the manual exchange.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="arena-probe-") as folder:
        logs = Path(folder)
        exe = args.probe.resolve()
        try:
            verify_direct(exe, logs)
            verify_punch(exe, logs)
            verify_failure(exe, logs)
        except Exception:
            for path in sorted(logs.glob("*.log")):
                print(path.name, re.sub(r"^((?:Host invitation|Return code): ).+$", r"\1<redacted>",
                                        path.read_text(), flags=re.MULTILINE))
            raise


if __name__ == "__main__":
    main()
