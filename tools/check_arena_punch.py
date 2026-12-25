"""Play a network Arena match through a simulated NAT that only the two-code path can open.

The game's own hosting and joining code runs in separate processes on loopback. Each
process sits behind a simulated router that drops inbound packets until that process has
sent something to the peer and forgets a mapping after 30 idle seconds. In the
three-player run it also shows other peers a different port than STUN reported.
Real routers may behave differently.
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import select
import signal
import socket
import struct
import subprocess
import threading
import time

from check_localhost_arena import invitation_payload, verify_logs, wrong_invitation_token

COOKIE = 0x2112A442
PROBE = b"NFP\x01"
MAPPING_LIFETIME = 30.0
IDLE_EXCHANGE = 36.0


def udp_socket() -> socket.socket:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("127.0.0.1", 0))
    return sock


class Inside:
    """One process and its router."""

    def __init__(self, address, number, changed_ports):
        self.address = address
        self.number = number
        self.mapped = udp_socket()  # the endpoint STUN reports
        self.egress = udp_socket() if changed_ports else self.mapped  # the port other peers see
        self.contacted = set()  # peers this side has sent to
        self.last_sent = time.monotonic()
        self.stun_requests = 0


class SimulatedNat:
    def __init__(self, filtering: bool, changed_ports: bool):
        self.filtering = filtering
        self.changed_ports = changed_ports
        self.insides: dict[tuple[str, int], Inside] = {}
        self.owners: dict[socket.socket, Inside] = {}
        self.stun = [udp_socket(), udp_socket()]
        self.stun_changed = udp_socket()  # reports another port, like a router with a mapping per destination
        self.blocked: dict[tuple[int, int], int] = {}
        self.delivered: dict[tuple[int, int], int] = {}
        self.probes: dict[tuple[int, int], int] = {}
        self.expired = 0
        self.error = None
        self.stopped = threading.Event()
        self.worker = threading.Thread(target=self.run, daemon=True)
        self.worker.start()

    def stun_args(self, changed=False):
        servers = [self.stun[0], self.stun_changed if changed else self.stun[1]]
        return [item for sock in servers for item in ("--arena-stun", f"127.0.0.1:{sock.getsockname()[1]}")]

    def inside(self, address) -> Inside:
        if address not in self.insides:
            entry = self.insides[address] = Inside(address, len(self.insides), self.changed_ports)
            self.owners[entry.mapped] = self.owners[entry.egress] = entry
        return self.insides[address]

    def run(self):
        try:
            while not self.stopped.is_set():
                for sock in select.select([*self.stun, self.stun_changed, *self.owners], [], [], 0.05)[0]:
                    self.receive(sock)
        except Exception as error:  # reported by the main thread
            self.error = error

    def receive(self, sock):
        packet, source = sock.recvfrom(4096)
        now = time.monotonic()
        sender = self.inside(source)
        if now - sender.last_sent > MAPPING_LIFETIME:
            self.expired += 1
            sender.contacted.clear()
        sender.last_sent = now
        if sock not in self.owners:
            if len(packet) != 20 or packet[:8] != struct.pack("!HHI", 1, 0, COOKIE):
                return
            sender.stun_requests += 1
            port = sender.mapped.getsockname()[1]
            if sock is self.stun_changed:
                port = sender.egress.getsockname()[1]
            value = struct.pack("!HHBBHI", 0x0020, 8, 0, 1, port ^ (COOKIE >> 16), 0x7F000001 ^ COOKIE)
            sock.sendto(struct.pack("!HHI", 0x0101, len(value), COOKIE) + packet[8:] + value, source)
            return
        receiver = self.owners[sock]
        sender.contacted.add(receiver.number)
        route = (sender.number, receiver.number)
        idle = now - receiver.last_sent > MAPPING_LIFETIME
        if self.filtering and (idle or sender.number not in receiver.contacted):
            self.blocked[route] = self.blocked.get(route, 0) + 1
            return
        if packet.startswith(PROBE):
            self.probes[route] = self.probes.get(route, 0) + 1
            if self.probes[route] == 1:
                sender.egress.sendto(PROBE, receiver.address)  # lost, with a truncated one in its place
                return
            forged = bytearray(packet)
            forged[6] ^= 1
            sender.egress.sendto(forged, receiver.address)
            sender.egress.sendto(packet, receiver.address)
        self.delivered[route] = self.delivered.get(route, 0) + 1
        sender.egress.sendto(packet, receiver.address)

    def count(self, table, sender=None, receiver=None):
        return sum(n for (a, b), n in list(table.items()) if sender in (None, a) and receiver in (None, b))

    def close(self):
        self.stopped.set()
        self.worker.join()
        for sock in (*self.stun, self.stun_changed, *self.owners):
            sock.close()


class Run:
    def __init__(self, exe: Path, disc: Path, logs: Path, players: int, filtering: bool = True,
                 changed_ports: bool = False):
        self.logs = logs
        logs.mkdir(parents=True, exist_ok=True)
        for stale in logs.glob("*.code"):
            stale.unlink()
        # A separate home keeps the runs away from the player's settings, saves and nightfire.log.
        self.home = logs / "home"
        (self.home / "Library" / "Application Support").mkdir(parents=True, exist_ok=True)
        config = logs / "nightfire-test.ini"
        config.write_text("[ui]\nskip_intro_videos=true\n")
        self.base = [str(exe), "--disc", str(disc), "--config", str(config), "--novsync", "--fps-cap", "60", "--height", "480"]
        self.players = players
        self.processes: dict[str, subprocess.Popen] = {}
        self.nat = SimulatedNat(filtering, changed_ports)
        self.codes: list[str] = []

    def launch(self, name, args):
        with (self.logs / f"{name}.log").open("w") as output:
            self.processes[name] = subprocess.Popen(self.base + args, stdout=output, stderr=subprocess.STDOUT,
                                                    env={**os.environ, "HOME": str(self.home)})

    def log(self, name):
        return (self.logs / f"{name}.log").read_text(errors="replace")

    def wait(self, name, pattern, timeout=20.0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.nat.error:
                raise RuntimeError(f"The simulated NAT failed: {self.nat.error}")
            if match := re.search(pattern, self.log(name), re.MULTILINE):
                return match
            if self.processes[name].poll() is not None:
                break
            time.sleep(0.02)
        raise RuntimeError(f"Expected '{pattern}' in {name}.log")

    def host(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        self.launch("host", ["--arena-host", f"127.0.0.1:{port}", "--arena-invite", "--arena-test-duel",
                             "--arena-test-punch-loopback", "--arena-seed", "0x52cb9df2", "--width", "640",
                             "--arena-players", str(self.players), "--arena-input-delay-ticks", "3", "--arena-character", "0",
                             "--arena-no-port-map", "--arena-return-file", str(self.logs / "host.code"), *self.nat.stun_args()])
        self.invitation = self.wait("host", r"^Arena invitation: (\S+)$")[1]
        self.codes.append(self.invitation)
        host = self.nat.insides[("127.0.0.1", port)]
        expected = (0x7F000001 << 16) | host.mapped.getsockname()[1]
        if host.number != 0 or invitation_payload(self.invitation) >> 24 != expected:
            raise RuntimeError("The invitation does not carry the host's mapped endpoint")

    def guest(self, name, args=(), one_code=False):
        fixture = [] if one_code else ["--arena-test-punch-loopback", "--arena-return-file", str(self.logs / f"{name}.code")]
        self.launch(name, ["--arena-join-code", self.invitation, "--arena-character", "0", "--width", "720", *fixture, *args])

    def return_code(self, name):
        self.wait(name, "^Arena status: The host did not answer")
        code = (self.logs / f"{name}.code").read_text().strip()
        if (invitation_payload(code) ^ invitation_payload(self.invitation)) & 0xFFFFFF:
            raise RuntimeError("The return code does not carry the lobby's token")
        self.codes.append(code)
        return code

    def paste(self, code, status):
        before = self.log("host").count(status)
        (self.logs / "host.code").write_text(code + "\n")
        deadline = time.monotonic() + 5
        while self.log("host").count(status) == before:
            if time.monotonic() > deadline or self.processes["host"].poll() is not None:
                raise RuntimeError(f"The host did not report '{status}'")
            time.sleep(0.02)

    def connected(self, count, timeout=10.0):
        self.wait("host", f"^Arena lobby: {count} of {self.players} players connected", timeout)

    def stop(self, name):
        process = self.processes.pop(name)
        if process.poll() is None:
            process.send_signal(signal.SIGTERM)
            try:
                process.wait(5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()

    def finish(self, names):
        deadline = time.monotonic() + 180
        while any(self.processes[name].poll() is None for name in names):
            if any(self.processes[name].poll() not in (None, 0) for name in names) or time.monotonic() > deadline:
                raise RuntimeError("The match did not run to completion")
            time.sleep(0.1)
        verify_logs(self.logs, 0, None, None, self.players, [0] * self.players, None, False, 3, True, None, 0, "arena", "off")

    def check_punches(self, name, count, changed):
        punches = re.findall(rf"^Arena (?:host|join) \+[\d.]+s: punch result=connected sent=\d+ received=(\d+) rejected=(\d+) .*source_changed={int(changed)}$",
                             self.log(name), re.MULTILINE)
        if len(punches) != count or any(int(received) < 1 or int(rejected) < 1 for received, rejected in punches):
            raise RuntimeError(f"Missing punch diagnostics or a rejected probe in {name}.log")

    def check_privacy(self):
        """Only the CLI host's own "Arena invitation" line may show a code."""
        texts = {path: path.read_text(errors="replace") for path in [*self.logs.glob("*.log"), *self.home.rglob("*.log")]}
        for code in self.codes[1:]:
            for path, text in texts.items():
                if code in text or code.replace("-", "") in text:
                    raise RuntimeError(f"A return code reached {path.name}")

    def close(self):
        for name in list(self.processes):
            self.stop(name)
        self.nat.close()


def check_open_network(exe, disc, logs):
    run = Run(exe, disc, logs, 2, filtering=False)
    try:
        run.host()
        run.guest("one-code", one_code=True)
        run.connected(2)
    finally:
        run.close()
    print("Control: without filtering, the one-code path connects through the same simulated network.")


def check_two_players(exe, disc, logs):
    run = Run(exe, disc, logs, 2)
    nat = run.nat
    try:
        run.host()
        run.guest("one-code", one_code=True)
        run.guest("guest", nat.stun_args())
        run.wait("guest", "^Arena status: Connecting to the host")
        started = time.monotonic()
        code = run.return_code("guest")
        print(f"The guest showed its return code {time.monotonic() - started:.1f} s after it started connecting.")
        shown = time.monotonic()
        run.guest("no-address", ["--arena-stun", "127.0.0.1:9"])
        run.wait("no-address", "^Arena status: .*your public address was not found")
        run.stop("no-address")

        # The old path must fail by itself, and the lobby must sit idle past the mapping lifetime.
        old = run.processes["one-code"]
        if old.wait(40) != 1 or not re.search(
                r"^Arena join .*failed while connecting to the host: Could not connect to the Arena UDP host\.$",
                run.log("one-code"), re.MULTILINE):
            raise RuntimeError("The one-code guest should time out behind this NAT")
        if "players connected" in run.log("host") or nat.count(nat.delivered, receiver=0):
            raise RuntimeError("The NAT let a packet reach the host before it used a return code")
        print(f"The one-code path fails behind this NAT, which blocked {nat.count(nat.blocked, receiver=0)} packets to the host.")
        time.sleep(max(0.0, shown + IDLE_EXCHANGE - time.monotonic()))
        host = nat.insides[next(iter(nat.insides))]
        if nat.expired or host.stun_requests < 3:
            raise RuntimeError("A mapping expired during the exchange, or the host sent no keepalives")
        print(f"Mappings with a {MAPPING_LIFETIME:.0f} s lifetime survived a {IDLE_EXCHANGE:.0f} s exchange "
              f"({host.stun_requests - 1} host keepalives).")

        run.paste("not a code", "not a complete return code")
        run.paste(wrong_invitation_token(code), "belongs to a different lobby")
        run.paste(run.invitation, "your own invitation")
        if nat.probes or nat.count(nat.delivered):
            raise RuntimeError("The host sent probes for a rejected code")
        run.paste(code, "Return code accepted")
        run.connected(2)
        print("Rejected a malformed code, another lobby's code and the host's own invitation, then connected.")
        run.finish(["host", "guest"])
        run.check_punches("host", 1, False)
        run.check_punches("guest", 1, False)
        run.check_privacy()
    finally:
        run.close()
    print("Two players: match and rematch over the punched path, with lost, duplicated, truncated and forged probes.")


def check_three_players(exe, disc, logs):
    run = Run(exe, disc, logs, 3, changed_ports=True)
    try:
        run.host()
        run.guest("cancelled", run.nat.stun_args())
        run.guest("guest", run.nat.stun_args())
        abandoned = run.return_code("cancelled")
        first = run.return_code("guest")
        run.stop("cancelled")
        run.paste(abandoned, "Return code accepted")
        # The status is still "accepted" from the code before, and the host prints only changes.
        (logs / "host.code").write_text(first + "\n")
        run.connected(2)
        print("A guest connected while the host was still trying another guest that had cancelled.")
        # The player who cancelled tries again, now with a router that changes ports.
        run.guest("guest2", run.nat.stun_args(changed=True))
        second = run.return_code("guest2")
        run.wait("guest2", "^Arena status: .*Your router may still block the connection")
        run.wait("host", "^Arena status: Could not reach that guest", 35)
        run.paste(second, "Return code accepted")
        run.connected(3)
        run.finish(["host", "guest", "guest2"])
        run.check_punches("host", 2, True)
        run.check_punches("guest", 1, True)
        run.check_punches("guest2", 1, True)
        run.check_privacy()
    finally:
        run.close()
    print("Three players: cancellation, an unreachable code, a retry, and a match and rematch with two punched guests.")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("app_executable", type=Path)
    parser.add_argument("disc", type=Path)
    parser.add_argument("--logs", type=Path, required=True)
    parser.add_argument("--players", type=int, choices=(2, 3), nargs="+", default=[2, 3])
    args = parser.parse_args()
    exe, disc, logs = args.app_executable.resolve(), args.disc.resolve(), args.logs.resolve()
    try:
        check_open_network(exe, disc, logs / "open")
        if 2 in args.players:
            check_two_players(exe, disc, logs / "two")
        if 3 in args.players:
            check_three_players(exe, disc, logs / "three")
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f"{error}\nLogs are in {logs}\n")


if __name__ == "__main__":
    main()
