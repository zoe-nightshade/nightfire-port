"""Run a network Arena match and rematch in two to four desktop app processes."""

from __future__ import annotations

import argparse
from ipaddress import IPv4Address
from itertools import zip_longest
from pathlib import Path
import re
import signal
import socket
import subprocess
import struct
import time
import threading

from arena_link_proxy import LinkProxy
from compare_arena_desync import differences, read_states


ASSAULT_MODES = ("demolition", "protection")
SURVIVAL_MODES = ("assassination", "top-agent")
DISC_MODES = ("uplink", "industrial-espionage", "goldeneye-strike")
TEAM_MODES = ("team-arena", "team-king-of-the-hill", "capture-the-flag", *ASSAULT_MODES, *DISC_MODES)
MODE_EVENTS = {
    "uplink": ("uplink_controlled",),
    "industrial-espionage": ("espionage_dropped", "espionage_rewarded"),
    "goldeneye-strike": ("goldeneye_targeted",),
    "assassination": ("assassination_promoted",),
    "top-agent": ("top_agent_remaining_life",),
}


class NatPmpFixture:
    def __init__(self, gameplay_port: int):
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind(("127.0.0.1", 5351))
        self.socket.settimeout(0.2)
        self.gameplay_port = gameplay_port
        self.mapped_port = gameplay_port + 1 if gameplay_port < 65535 else gameplay_port - 1
        self.requests: list[tuple[int, int]] = []
        self.stopped = threading.Event()
        self.worker = threading.Thread(target=self.serve)
        self.worker.start()

    def serve(self):
        while not self.stopped.is_set():
            try:
                request, source = self.socket.recvfrom(64)
            except socket.timeout:
                continue
            if request == b"\x00\x00":
                self.socket.sendto(struct.pack("!BBHII", 0, 128, 0, 1, 0xCB00710A), source)
            elif len(request) == 12 and request[:4] == b"\x00\x01\x00\x00":
                private, public, lifetime = struct.unpack("!HHI", request[4:])
                if private != self.gameplay_port:
                    continue
                self.requests.append((public, lifetime))
                self.socket.sendto(struct.pack("!BBHIHHI", 0, 129, 0, 1, private, self.mapped_port,
                                               4 if lifetime else 0), source)

    def verify(self, log: str):
        external = f"mapping=NAT-PMP external=203.0.113.10:{self.mapped_port}"
        if (external not in log or (self.gameplay_port, 300) not in self.requests or
                (self.mapped_port, 300) not in self.requests or (0, 0) not in self.requests):
            raise RuntimeError(f"NAT-PMP did not assign, renew, and delete its lease: {self.requests}")
        print("Verified NAT-PMP port assignment, lease renewal, and clean removal.")

    def close(self):
        self.stopped.set()
        self.worker.join()
        self.socket.close()


INVITATION_ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"


def invitation_payload(code: str) -> int:
    group = f"[{INVITATION_ALPHABET}]{{4}}"
    if not re.fullmatch(f"{group}(?:-{group}){{3}}", code):
        raise RuntimeError("Expected a compact 16-character Arena invitation")
    packed = 0
    for symbol in code.replace("-", ""):
        packed = (packed << 5) | INVITATION_ALPHABET.index(symbol)
    return packed >> 6


def wrong_invitation_token(code: str) -> str:
    return encode_invitation(invitation_payload(code) ^ 1)


def encode_invitation(payload: int) -> str:
    remainder = payload << 6
    while remainder.bit_length() > 6:
        remainder ^= 0x6F << (remainder.bit_length() - 7)
    packed = (payload << 6) | (remainder ^ 0x3F)
    return "".join(INVITATION_ALPHABET[(packed >> bit) & 31] for bit in range(75, -1, -5))


def run_duel(exe: Path, disc: Path, logs: Path, delay_ms: int, address: IPv4Address | None,
             desync: str | None, startup: str | None, players: int, characters: list[int],
             fps: list[int] | None, render_stall: bool, input_delay_ticks: int | None,
             look_preview: str | None, bots: int, mode: str, vehicles: str, transport: str, invite: bool, natpmp_test: bool,
             link: list[float] | None = None, link_seed: int = 1, late: str | None = None, lobby: bool = False,
             plugins: Path | None = None, modifiers: tuple[str, ...] = ()) -> None:
    bind_address = str(address) if address else "127.0.0.1"
    socket_type = socket.SOCK_DGRAM if transport == "enet" else socket.SOCK_STREAM
    with socket.socket(socket.AF_INET, socket_type) as listener:
        listener.bind((bind_address, 0))
        port = str(listener.getsockname()[1])
    endpoint = f"{bind_address}:{port}" if address or natpmp_test else port
    logs.mkdir(parents=True, exist_ok=True)
    config = logs / "nightfire-test.ini"
    config.write_text("[ui]\nskip_intro_videos=true\n")
    base = [str(exe), "--disc", str(disc), "--config", str(config), "--novsync", "--height", "480",
            "--arena-transport", transport]
    peers = [("host", ["--arena-host", endpoint, "--arena-test-duel", "--arena-seed", "0x52cb9df2", "--width", "640",
                       "--arena-players", str(players)])]
    if plugins is not None:
        base.extend(["--plugins", str(plugins.resolve())])
    for modifier in modifiers:
        peers[0][1].extend(["--arena-modifier", modifier])
    if vehicles != "off":
        peers[0][1].extend(["--arena-mini-vehicles", vehicles])
    if mode != "arena":
        peers[0][1].extend(["--arena-mode", mode])
    if bots:
        peers[0][1].extend(["--arena-bots", str(bots)])
    for number in range(1, players):
        name = "guest" if number == 1 else f"guest{number}"
        peers.append((name, ["--arena-join", endpoint, "--arena-delay-ms", str(delay_ms if number == players - 1 else 0),
                            "--width", str(720 + 80 * number), "--fov", str(66 + 6 * number)]))
    for (_, args), character in zip(peers, characters):
        args.extend(["--arena-character", str(character)])
    if lobby:
        for _, args in peers:
            args.append("--arena-test-lobby")
    if fps:
        for (_, args), cap in zip(peers, fps):
            args.extend(["--fps-cap", str(cap)])
    if render_stall:
        peers[1][1].append("--arena-test-render-stall")
    if input_delay_ticks is not None:
        peers[0][1].extend(["--arena-input-delay-ticks", str(input_delay_ticks)])
    if look_preview:
        peers[1][1].append("--arena-test-look")
        if look_preview == "off":
            peers[1][1].append("--no-instant-mouse")
        if look_preview == "no-interp":
            peers[1][1].append("--no-interp")
    if desync:
        peers[1][1].append("--arena-test-final-desync" if desync == "final" else "--arena-test-desync")
    if startup:
        peers[1][1].extend(["--arena-test-startup", startup])
    expected_exit = 1 if startup in ("build", "assets") else 0
    processes: list[tuple[str, subprocess.Popen]] = []
    stun = None
    natpmp = None
    proxy = None
    paused = late is not None
    if link:
        proxy = LinkProxy(int(port), link[0], link[1], link[2] / 100, link_seed)
        if not invite:
            for _, args in peers[1:]:
                args[args.index("--arena-join") + 1] = str(proxy.port)
    if invite:
        stun = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        stun.bind(("127.0.0.1", 0))
        stun.settimeout(0.1)
        peers[0][1].extend(["--arena-invite", "--arena-stun", f"127.0.0.1:{stun.getsockname()[1]}"])
        peers[0][1].append("--arena-test-natpmp-loopback" if natpmp_test else "--arena-no-port-map")
    try:
        if natpmp_test:
            natpmp = NatPmpFixture(int(port))
        for index, (peer, args) in enumerate(peers):
            if invite and index:
                host_log = logs / "host.log"
                deadline = time.monotonic() + 20
                addressed_gameplay_socket = False
                while True:
                    log = host_log.read_text()
                    same_computer = re.search(r"^Arena same-computer invitation: ([A-Z0-9-]+)$", log, re.MULTILINE)
                    internet = re.search(r"^Arena invitation: ([A-Z0-9-]+)$", log, re.MULTILINE)
                    if same_computer and f"stun=127.0.0.1:{port}" in log and (internet or not natpmp_test):
                        break
                    if processes[0][1].poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError("The ENet host did not publish the expected invitations")
                    try:
                        request, source = stun.recvfrom(256)
                    except socket.timeout:
                        continue
                    if source[1] != int(port) or len(request) != 20 or request[:8] != bytes.fromhex("000100002112a442"):
                        raise RuntimeError("STUN did not query from the bound gameplay socket")
                    addressed_gameplay_socket = True
                    mapping = struct.pack("!HHBBHI", 0x0020, 8, 0, 1, source[1] ^ 0x2112, 0x7F000001 ^ 0x2112A442)
                    stun.sendto(bytes.fromhex("0101000c") + request[4:] + mapping, source)
                if not addressed_gameplay_socket or f"stun=127.0.0.1:{port}" not in host_log.read_text():
                    raise RuntimeError("The ENet host did not confirm its same-socket STUN reply")
                local_payload = invitation_payload(same_computer[1])
                expected_local = (int(IPv4Address("127.0.0.1")) << 16) | int(port)
                if local_payload >> 24 != expected_local:
                    raise RuntimeError("The same-computer invitation did not use the local UDP port")
                if natpmp:
                    internet_payload = invitation_payload(internet[1])
                    expected_internet = (int(IPv4Address("203.0.113.10")) << 16) | natpmp.mapped_port
                    if internet_payload >> 24 != expected_internet:
                        raise RuntimeError("The internet invitation did not use the external UDP port")
                    if (internet_payload ^ local_payload) & 0xFFFFFF:
                        raise RuntimeError("The invitations did not share the same lobby token")
                rejected = subprocess.run(
                    base + ["--arena-join-code", wrong_invitation_token(same_computer[1]), "--arena-character", "0"],
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15)
                if (rejected.returncode != 1 or processes[0][1].poll() is not None or
                        "The guest sent an invalid Arena invitation." not in host_log.read_text()):
                    raise RuntimeError("The host did not reject the wrong invitation token and keep listening")
                offset = args.index("--arena-join")
                code = same_computer[1]
                if proxy:
                    code = encode_invitation((local_payload & ~(0xFFFF << 24)) | (proxy.port << 24))
                args[offset:offset + 2] = ["--arena-join-code", code]
                print("Verified same-socket STUN and the same-computer invitation's bound endpoint.")

            with (logs / f"{peer}.log").open("w") as output:
                processes.append((peer, subprocess.Popen(base + args, stdout=output, stderr=subprocess.STDOUT)))
            if (bots or mode != "arena") and 0 < index < players - 1:
                # Keep the association of characters with spawn slots repeatable.
                connected = f"Arena lobby: {index + 1} of {players} players connected."
                deadline = time.monotonic() + 30
                while connected not in (logs / "host.log").read_text(errors="replace"):
                    if time.monotonic() >= deadline or any(proc.poll() is not None for _, proc in processes):
                        raise RuntimeError(f"The host did not assign a slot to {peer}")
                    time.sleep(0.05)
        timeout = 240 if mode in ASSAULT_MODES else (180 if bots or players > 2 or vehicles != "off" else 100)
        deadline = time.monotonic() + timeout
        while any(proc.poll() is None for _, proc in processes):
            for peer, proc in processes:
                if proc.poll() not in (None, expected_exit):
                    raise RuntimeError(f"{peer} exited with {proc.returncode}")
            if paused and re.search("Arena roster: " if late == "guest" else
                                    f"Arena input delay chosen|{players} of {players} players connected"
                                    if input_delay_ticks is not None or not invite else "Arena input delay chosen",
                                    (logs / f"{late}.log").read_text(errors="replace")):
                # Stop one process between the shared setup and the end of its loading.
                # The host logs its last flushed line before the setup exchange.
                paused = False
                if late == "host":
                    time.sleep(0.6)
                process = next(proc for peer, proc in processes if peer == late)
                process.send_signal(signal.SIGSTOP)
                time.sleep(4)
                process.send_signal(signal.SIGCONT)
            if time.monotonic() >= deadline:
                raise RuntimeError("Desktop Arena duel timed out")
            time.sleep(0.02 if paused else 0.1)
        for peer, proc in processes:
            if proc.returncode != expected_exit:
                raise RuntimeError(f"{peer} exited with {proc.returncode}")
        if natpmp:
            natpmp.verify((logs / "host.log").read_text())
        elif invite and "Arena invitation: " in (logs / "host.log").read_text():
            raise RuntimeError("A private-only endpoint should not produce an internet invitation")
    finally:
        if stun is not None:
            stun.close()
        if proxy:
            print(f"The simulated link dropped {proxy.dropped} of {proxy.count} packets.")
            proxy.close()
        for _, proc in processes:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        if natpmp:
            natpmp.close()

    print(f"Ran {players} instances using {bind_address}:{port}")


def verify_lobby(logs: Path) -> None:
    """The duel, a match hosted by the guest and one hosted by the host, all over one connection."""
    runs = [(logs / f"{name}.log").read_text(errors="replace") for name in ("host", "guest")]
    matches = [re.findall(r"^localhost_match round=(\d+) level=(\S+) (score_limit=(\d+) seed=(\S+) slots=05 delay=\d+)$", run, re.MULTILINE)
               for run in runs]
    if matches[0] != matches[1] or [match[0] for match in matches[0]] != ["1", "2", "3"]:
        raise RuntimeError(f"The peers did not play the same three matches: {matches}")
    levels = [match[1] for match in matches[0]]
    if levels[1] == levels[0] or levels[2] != levels[1]:
        raise RuntimeError(f"The guest's change of map was not kept: {levels}")
    limits = [int(match[3]) for match in matches[0]]
    if limits[1] != limits[0] + 1 or limits[2] != limits[1]:
        raise RuntimeError(f"The guest's change to the score limit was not kept: {limits}")
    if len({match[4] for match in matches[0]}) != 3:
        raise RuntimeError("The matches reused a seed")
    for run in runs:
        lobbies = re.findall(r"^localhost_lobby round=(\d+)", run, re.MULTILINE)
        if lobbies != ["1", "2"]:
            raise RuntimeError(f"Expected a lobby after the first two matches, got {lobbies}")
        for number in ("1", "2", "3"):
            verified = re.findall(rf"^localhost_verified round={number} tick=\d+", run, re.MULTILINE)
            if len(verified) < 4:
                raise RuntimeError(f"Match {number} was not verified while it was played")
        if "arena_desync round=" in run or "localhost_main_menu rounds=3" not in run:
            raise RuntimeError("The matches did not end in the main menu without a desync")
        if re.search(r"connected to the host|a guest connected", run[run.index("localhost_match round=1"):]):
            raise RuntimeError("The players connected again after the first match")
    if "localhost_final_verified round=1" not in runs[0] or "A player ended the match." not in runs[1]:
        raise RuntimeError("The players did not leave the matches as scripted")
    print("Three matches over one connection: the duel, one the guest hosted with another map and score limit, and one the host hosted.")


def verify_desync(runs: list[str], phase: str) -> None:
    initial = phase == "initial"
    reported = []
    histories = []
    for run in runs:
        line = re.search(rf"arena_desync round=1 tick=(\d+) .*phase={phase} local_hash=(\w+) peer_hash=(\w+)", run)
        start = re.search(r"localhost_tick (\d+)", run)
        if initial and (not line or start or "localhost_ready" in run):
            raise RuntimeError("The initial mismatch did not prevent the first tick")
        if phase == "play" and (not line or not start or int(line[1]) != int(start[1]) + 29):
            raise RuntimeError("The first state checkpoint did not detect the injected desync")
        if phase == "final":
            if not line or not start or f"localhost_result tick={line[1]} " not in run:
                raise RuntimeError("The final checkpoint did not detect the injected desync at match end")
            first, final = int(start[1]), int(line[1])
            previous = first - 1 + ((final - first) // 30) * 30
            if previous < first or f"localhost_verified round=1 tick={previous}\n" not in run:
                raise RuntimeError("The last periodic checkpoint did not pass before the final mismatch")
            if "localhost_final_verified" in run or "localhost_rematch_requested" in run:
                raise RuntimeError("An inconsistent final result was accepted")
        reported.append((line[1], line[2], line[3]))
        mismatches = re.findall(r"^arena_desync_component (\w+) mismatch", run, re.MULTILINE)
        if mismatches != ["participants"]:
            raise RuntimeError(f"Expected only participant state to differ, got {mismatches}")
        histories.append(re.findall(r"^arena_desync_input .+", run, re.MULTILINE))
        if len(histories[-1]) != (0 if initial else 60):
            raise RuntimeError("Unexpected input history at the mismatching checkpoint")
        if "localhost_desync_notice" not in run or "localhost_main_menu rounds=1" not in run:
            raise RuntimeError("The desync did not return the player to the main menu with a notice")
        if phase != "final" and "localhost_result" in run:
            raise RuntimeError("A desynced match ran to completion")
    if histories[0] != histories[1]:
        raise RuntimeError("The peers logged different input histories")
    states = [read_states(run) for run in runs]
    if states[0].keys() != states[1].keys() or not states[0]:
        raise RuntimeError("The peers did not log player values for the same ticks")
    ticks = {tick for _, tick, _ in states[0]}
    if max(ticks) != int(reported[0][0]) or (phase == "play" and len(ticks) != 30) or (initial and len(ticks) != 1):
        raise RuntimeError(f"Unexpected player value history: {min(ticks)} to {max(ticks)}")
    changed = differences(*states)
    if [(key[1], key[2], list(fields)) for key, fields in changed.items()] != [(max(ticks), 0, ["health"])]:
        raise RuntimeError(f"Expected only the injected health change, got {changed}")
    tick, local, peer = reported[0]
    if local == peer or reported[1] != (tick, peer, local):
        raise RuntimeError("The peers did not log the same two checkpoint hashes")
    if initial:
        print(f"Both instances rejected different initial participant state at tick {tick}, before any input.")
    else:
        print(f"Both instances detected the {phase} participant desync at tick {tick}, recorded inputs, and returned to the main menu.")


def verify_pacing(runs: list[str], names: list[str], fps: list[int] | None, render_stall: bool,
                  input_delay_ticks: int | None) -> None:
    for index, (run, name) in enumerate(zip(runs, names)):
        metrics = re.findall(
            r"^localhost_pacing round=(\d+) seconds=\S+ ticks=\d+ frames=\d+ tps=(\S+) fps=(\S+) catchup=(\d+) max_batch=(\d+)"
            r"(?: input_delay=(\d+) peak_lead=(\d+))?$",
            run, re.MULTILINE,
        )
        if [row[0] for row in metrics] != ["1", "2"]:
            raise RuntimeError(f"Missing pacing metrics for {name}")
        for round_, ticks, frames, catchup, batch, configured, peak_lead in metrics:
            if not 57 <= float(ticks) <= 61 or not 1 <= int(batch) <= 4:
                raise RuntimeError(f"{name} round {round_} ran at {ticks} ticks/s with a batch size of {batch}")
            if fps and not 0 < float(frames) <= fps[index] + 2:
                raise RuntimeError(f"{name} round {round_} rendered at {frames} FPS with a cap of {fps[index]}")
            if render_stall and index == 1 and round_ == "1":
                first = re.search(r"^localhost_tick (\d+) ", run, re.MULTILINE)
                stall = re.search(r"^localhost_render_stall tick=(\d+) ms=120$", run, re.MULTILINE)
                if not first or not stall or int(stall[1]) - int(first[1]) < 89 or int(catchup) == 0 or int(batch) < 2:
                    raise RuntimeError("Guest did not catch up after the injected render stall")
            lead = ""
            if input_delay_ticks is not None:
                if configured != str(input_delay_ticks) or not peak_lead or not input_delay_ticks < int(peak_lead) <= 32:
                    raise RuntimeError(f"{name} round {round_} did not use the shared bounded input delay")
                lead = f", {peak_lead} ticks peak input lead"
            print(f"{name} round {round_}: {ticks} ticks/s at {frames} FPS, {catchup} catch-up ticks{lead}")


def verify_diagnostics(run: str, local: int, peers: set[int], results: list[str],
                       first_tick: int, expect_remote_wait: bool, expect_render_stall: bool,
                       require_latency: bool) -> None:
    def records(prefix: str) -> list[dict[str, str]]:
        return [dict(field.split("=", 1) for field in line.split()[1:])
                for line in run.splitlines() if line.startswith(prefix + " ")]

    summaries = records("arena_stats")
    links = records("arena_peer_stats")
    if len(summaries) != len(results) or len(links) != len(results) * len(peers):
        raise RuntimeError(f"Missing round or peer diagnostics for slot {local}")
    require_latency = require_latency or any("input_samples" in summary for summary in summaries)
    for number, (summary, result) in enumerate(zip(summaries, results), start=1):
        result_tick = int(result.split()[1].split("=", 1)[1])
        if (summary["round"], summary["slot"], summary["status"], int(summary["ticks"])) != (
                str(number), str(local), "finished", result_tick - first_tick + 1):
            raise RuntimeError(f"Invalid round diagnostics for slot {local}")
        round_links = [link for link in links if link["round"] == str(number)]
        if {int(link["peer"]) for link in round_links} != peers or len(round_links) != len(peers):
            raise RuntimeError(f"Incorrect peer diagnostics for slot {local}")
        if any(int(link["rtt_samples"]) < 1 or min(float(link["rtt_ms"]), float(link["jitter_ms"])) < 0
               for link in round_links):
            raise RuntimeError(f"Missing RTT or jitter samples for slot {local}")
        if not 0 <= float(summary["longest_stall_ms"]) <= float(summary["stall_ms"]):
            raise RuntimeError(f"Invalid stall durations for slot {local}")
        if expect_remote_wait and not any(float(link["missing_input_ms"]) > 0 for link in round_links):
            raise RuntimeError("The host diagnostics did not attribute any wait to a delayed peer")
        if number == 1 and expect_render_stall and float(summary["longest_render_ms"]) < 100:
            raise RuntimeError("The guest diagnostics missed the injected render stall")
        if require_latency:
            if "input_samples" not in summary:
                raise RuntimeError(f"Missing input latency diagnostics for slot {local}")
            ticks = int(summary["ticks"])
            delay = int(summary["input_delay_ticks"])
            if int(summary["input_samples"]) != max(0, ticks - delay):
                raise RuntimeError(f"Slot {local} counted unsampled startup or unconsumed inputs")
            mean, p50, p95, maximum = (float(summary[f"input_latency_{stat}_ms"])
                                       for stat in ("mean", "p50", "p95", "max"))
            if not (0 <= p50 <= p95 <= maximum and 0 <= mean <= maximum):
                raise RuntimeError(f"Invalid input latency metrics for slot {local}")
            leads = [int(value) for value in summary["input_lead_counts"].split(",")]
            if (len(leads) != int(summary["input_lead_peak"]) + 1 or min(leads) < 0 or sum(leads) != ticks or
                    abs(sum(lead * count for lead, count in enumerate(leads)) / ticks -
                        float(summary["input_lead_avg"])) > 0.0051):
                raise RuntimeError(f"Invalid input lead distribution for slot {local}")
            lag = float(summary["schedule_lag_max_ms"])
            behind = float(summary["behind_schedule_ms"])
            catchup = float(summary["longest_catchup_ms"])
            if (not 0 <= float(summary["schedule_lag_mean_ms"]) <= lag or
                    not 0 <= catchup <= behind <= float(summary["seconds"]) * 1000 + 1 or
                    not 0 < float(summary["tick_processing_mean_ms"]) <= float(summary["tick_processing_max_ms"])):
                raise RuntimeError(f"Invalid simulation timings for slot {local}")
            if number == 1 and expect_render_stall and min(lag, catchup) < 80:
                raise RuntimeError(f"Slot {local} missed schedule lag or recovery after the render stall")
            print(f"Slot {local} round {number}: capture to simulation p50={p50:g} ms, p95={p95:g} ms, "
                  f"max={maximum:.2f} ms, mean={mean:.2f} ms. "
                  f"Schedule lag peak={lag:.2f} ms, behind={behind:.2f} ms, longest recovery={catchup:.2f} ms.")
    print(f"Slot {local} reported RTT and stall diagnostics for both rounds.")


def verify_logs(logs: Path, delay_ms: int, desync: str | None, startup: str | None, players: int,
                characters: list[int], fps: list[int] | None, render_stall: bool,
                input_delay_ticks: int | None, diagnostics: bool, look_preview: str | None, bots: int, mode: str, vehicles: str,
                *, current_run: bool = True) -> None:
    names = ["host", "guest"] + [f"guest{i}" for i in range(2, players)]
    runs = [(logs / f"{name}.log").read_text(errors="replace") for name in names]
    if startup in ("build", "assets"):
        reason = "different simulation builds" if startup == "build" else "different game data"
        if any(reason not in run or "localhost_round" in run for run in runs):
            raise RuntimeError(f"Both peers should reject {reason} before loading")
        print(f"Both instances rejected {reason} before loading the arena.")
        return
    if desync or startup == "state":
        verify_desync(runs, "initial" if startup == "state" else desync)
        return
    traces = [re.findall(r"localhost_tick [^\r\n]+", run) for run in runs]
    if not all(traces):
        raise RuntimeError("Missing Arena tick trace")
    for frames in zip_longest(*traces):
        for name, frame in zip(names[1:], frames[1:]):
            if frames[0] != frame:
                raise RuntimeError(f"Arena simulations diverged\nhost  {frames[0]}\n{name} {frame}")
    results = [re.findall(r"localhost_result [^\r\n]+", run) for run in runs]
    if len(results[0]) != 2 or any(result != results[0] for result in results[1:]):
        raise RuntimeError(f"Expected matching results for two rounds, got {results}")
    expected_slots = [0, 2, 1, 3][:players]
    expected_mask = sum(1 << slot for slot in expected_slots)
    rosters = [re.findall(r"^Arena roster: slot=(\d+) skin=([0-9a-f]+) name=([0-9a-f]+)", run, re.MULTILINE)
               for run in runs]
    if any(rosters):
        if [int(slot) for slot, _, _ in rosters[0]] != expected_slots or any(r != rosters[0] for r in rosters[1:]):
            raise RuntimeError("Peers did not agree on the character roster")
        if len({(skin, label) for _, skin, label in rosters[0]}) != len(set(characters)):
            raise RuntimeError("Arena did not preserve the selected character variety")
    if bots:
        bot_rosters = [re.findall(r"^Arena bot roster: slot=(\d+) skin=(\w+) name=(\w+)", run, re.MULTILINE)
                       for run in runs]
        if [int(slot) for slot, _, _ in bot_rosters[0]] != list(range(4, 4 + bots)) or any(
                roster != bot_rosters[0] for roster in bot_rosters[1:]):
            raise RuntimeError("Peers did not agree on the configured bot roster")
        activity = [re.findall(r"^localhost_bots tick=\d+ spawned=(\d+) moved=(\d+) fired=(\d+) respawned=(\d+) kills=(\d+)",
                               run, re.MULTILINE) for run in runs]
        if len(activity[0]) != 2 or any(records != activity[0] for records in activity[1:]):
            raise RuntimeError("Peers did not agree on bot activity for both rounds")
        for spawned, moved, fired, respawned, kills in activity[0]:
            if int(spawned) != bots or min(int(moved), int(fired), int(kills)) < 1:
                raise RuntimeError("The shared match did not exercise bot movement, shooting, and scoring")
            print(f"Bots spawned {spawned}, moved {moved}, fired {fired}, respawned {respawned}, kills {kills}.")
    if mode in TEAM_MODES:
        teams = dict((slot, "MI6" if index % 2 == 0 else "Phoenix")
                     for index, slot in enumerate(expected_slots + list(range(4, 4 + bots))))
        for run in runs:
            assigned = {int(slot): team for slot, team in re.findall(r"^Arena team: slot=(\d+) team=(\w+)$", run, re.MULTILINE)}
            if assigned != teams or f"Arena mode: {mode}." not in run:
                raise RuntimeError("A peer did not load the shared team assignments")
            if mode == "team-arena" and not bots and players == 4 and run.count("localhost_friendly_fire blocked") != 2:
                raise RuntimeError("The four-player fixture did not verify friendly fire in both rounds")
    if mode.endswith("king-of-the-hill") and not bots:
        if any(run.count("localhost_hill_contested points=1,1") != 2 for run in runs):
            raise RuntimeError("The hill fixture did not verify contested scoring in both rounds")
    if mode == "capture-the-flag" and not bots:
        for run in runs:
            if any(run.count(f"localhost_flag_{event}") != count
                   for event, count in (("picked_up", 4), ("dropped", 2), ("returned", 2))):
                raise RuntimeError("The flag fixture did not verify pickups, drops, and returns in both rounds")
    if mode in ASSAULT_MODES:
        for run in runs:
            for event, rounds in (("detonated", ["1", "3"]), ("defended", ["2"]), ("reset", ["2", "3"])):
                actual = re.findall(rf"^localhost_assault_{event} round=(\d+)$", run, re.MULTILINE)
                if actual != rounds * 2:
                    raise RuntimeError(f"The assault fixture did not verify {event} in both matches")
    if not bots:
        for event in MODE_EVENTS.get(mode, ()):
            if any(run.count(f"localhost_{event}") != 2 for run in runs):
                raise RuntimeError(f"The {mode} fixture did not verify {event} in both matches")
    if vehicles != "off":
        for run in runs:
            if f"Arena mini-vehicles: {vehicles}." not in run or any(
                    run.count(f"localhost_vehicle_{event}") != 2 for event in ("operated", "exited", "respawned")):
                raise RuntimeError("The vehicle fixture did not verify operation, exit, and respawn in both matches")
    seen_slots = []
    require_final = current_run or any("localhost_final_verified" in run for run in runs)
    for index, run in enumerate(runs):
        roster = re.search(r"localhost_peer slot=(\d+) slots=([0-9a-f]+)", run)
        if not roster or int(roster[2], 16) != expected_mask:
            raise RuntimeError("A peer did not load the shared roster")
        slot = int(roster[1])
        seen_slots.append(slot)
        checkpoints = re.findall(r"localhost_verified round=(\d+) tick=(\d+)", run)
        for number, result in enumerate(results[0], start=1):
            result_tick = int(result.split()[1].split("=")[1])
            first_tick = int(traces[0][0].split()[1])
            last_checkpoint = first_tick - 1 + ((result_tick - first_tick + 1) // 30) * 30
            if require_final:
                final_line = f"localhost_final_verified round={number} tick={result_tick}\n"
                if final_line not in run:
                    raise RuntimeError(f"Round {number} did not verify the final result at tick {result_tick}")
                vote = run.find(f"localhost_rematch_requested round={number}\n")
                if 0 <= vote < run.index(final_line):
                    raise RuntimeError(f"Round {number} offered a rematch before final verification")
            elif (str(number), str(last_checkpoint)) not in checkpoints:
                raise RuntimeError(f"Round {number} did not verify through tick {last_checkpoint}")
            if f"localhost_ready round={number} tick={first_tick - 1} " not in run:
                raise RuntimeError(f"Round {number} skipped initial state verification")
            health = "100,100" if bots else "30,30"
            duration = 1 if bots or mode in ASSAULT_MODES else 5
            if f"localhost_rules round={number} duration={duration} team_id=0 health={health}" not in run:
                raise RuntimeError(f"Round {number} did not use the host's shared test rules")
        if re.findall(r"localhost_round (\d+)", run) != ["1", "2"]:
            raise RuntimeError("The rematch did not start exactly one new round")
        if run.count("localhost_rematch_requested round=1") != 1:
            raise RuntimeError("Each player must request a rematch once")
        if "localhost_main_menu rounds=2" not in run:
            raise RuntimeError("All players must return to the main menu")
        exit_slot = 0 if players == 2 else expected_slots[-1]
        if slot != exit_slot and "The other player left the Arena match." not in run:
            raise RuntimeError("A peer did not detect the ended connection")
        if diagnostics:
            verify_diagnostics(run, slot, set(expected_slots) - {slot}, results[0], first_tick,
                               slot == 0 and delay_ms * 60 > (input_delay_ticks or 0) * 1000,
                               index == 1 and render_stall, current_run)
    if sorted(seen_slots) != sorted(expected_slots) or seen_slots[0] != 0:
        raise RuntimeError(f"Invalid player assignments {seen_slots}")
    waits = [re.findall(r"localhost_waits (\d+)", run) for run in runs]
    if any(len(peer) != 2 for peer in waits):
        raise RuntimeError("Missing per-round wait counts")
    if delay_ms * 60 > (input_delay_ticks or 0) * 1000 and any(int(n) == 0 for n in waits[0]):
        raise RuntimeError("The delayed peer did not exercise the simulation wait")
    print(f"{len(traces[0])} identical ticks across two rounds with {delay_ms} ms guest input delay")
    for i, result in enumerate(results[0]):
        waits_label = ", ".join(f"{name} {wait[i]}" for name, wait in zip(names, waits))
        print(f"Round {i + 1}: {result} (waiting ticks: {waits_label})")
    print(f"All {players} instances returned to the main menu after {'the host' if players == 2 else 'a guest'} left.")
    if fps or render_stall or input_delay_ticks is not None:
        verify_pacing(runs, names, fps, render_stall, input_delay_ticks)
    if look_preview:
        frames = re.findall(
            r"^localhost_look_preview round=(\d+) simulated=(\d+) queued=(\d+) yaw=(\S+) pitch=(\S+) interp=(\d+)$",
            runs[1], re.MULTILINE,
        )
        if look_preview == "off":
            if frames:
                raise RuntimeError("The guest previewed input with instant mouse look disabled")
        elif [frame[0] for frame in frames] != ["1", "2"] or any(
                int(simulated) >= int(queued) or abs(float(yaw)) < 0.001 or interp != str(int(look_preview == "on"))
                for _, simulated, queued, yaw, _, interp in frames):
            raise RuntimeError("The guest did not preview queued mouse look before its simulation tick")
        for round_, simulated, queued, _, _, _ in frames:
            print(f"Guest round {round_}: previewed mouse input for tick {queued} while simulation was at {simulated}.")
    if startup == "slow":
        ready = re.search(r"localhost_ready round=1 tick=\d+ waited=(\d+)", runs[0])
        if not ready or int(ready[1]) < 15:
            raise RuntimeError("The host did not wait for the slow-loading guest")
        print(f"The host waited {ready[1]} tick opportunities for the guest before starting the first round.")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app_executable", type=Path, nargs="?")
    parser.add_argument("disc", type=Path, nargs="?")
    parser.add_argument("--logs", type=Path, required=True)
    parser.add_argument("--plugins", type=Path, help="Plugin folder used by all peers")
    parser.add_argument("--modifier", action="append", default=[], help="Enable a gameplay modifier on the host (repeatable)")
    parser.add_argument("--delay-ms", type=int, default=110)
    parser.add_argument("--input-delay-ticks", type=int, choices=range(16), help="Fixed input delay set by the Arena host")
    parser.add_argument("--address", type=IPv4Address, help="IPv4 address assigned to this machine for a two-process test")
    parser.add_argument("--compare-only", action="store_true", help="Compare existing host.log and guest.log")
    fault = parser.add_mutually_exclusive_group()
    fault.add_argument("--desync", action="store_true", help="Verify detection of a deliberate guest-side state change")
    fault.add_argument("--lobby", action="store_true", help="Play two more matches from the lobby instead of a rematch, each hosted by another player")
    fault.add_argument("--final-desync", action="store_true", help="Inject a guest-side state change on the final tick")
    parser.add_argument("--transport", choices=("tcp", "enet"), default="tcp")
    parser.add_argument("--invite", action="store_true", help="Join with the same-computer invitation and exercise a local fake STUN server")
    parser.add_argument("--fake-natpmp", action="store_true", help="Exercise lease assignment, renewal and removal")
    parser.add_argument("--link", type=float, nargs=3, metavar=("RTT_MS", "JITTER_MS", "LOSS_PERCENT"),
                        help="Put the guests behind a simulated internet link (ENet)")
    parser.add_argument("--link-seed", type=int, default=1)
    parser.add_argument("--late", choices=("host", "guest"), help="Pause this process for four seconds while it loads")
    parser.add_argument("--players", type=int, choices=(2, 3, 4), default=2)
    parser.add_argument("--mode", choices=("arena", "team-arena", "king-of-the-hill", "team-king-of-the-hill", "capture-the-flag", *ASSAULT_MODES, *DISC_MODES, *SURVIVAL_MODES), default="arena")
    parser.add_argument("--vehicles", choices=("off", "tanks", "helicopters"), default="off")
    parser.add_argument("--bots", type=int, choices=range(5), default=0)
    parser.add_argument("--characters", type=int, nargs="+", help="Character IDs in host and guest join order")
    fault.add_argument("--startup", choices=("slow", "build", "assets", "state"), help="Exercise a guest startup condition")
    parser.add_argument("--fps", type=int, nargs="+", help="Render caps in host and guest process order")
    parser.add_argument("--render-stall", action="store_true", help="Pause rendering for 120 ms on the first guest")
    parser.add_argument("--diagnostics", action="store_true", help="Validate per-round diagnostics in existing logs")
    parser.add_argument("--look-preview", choices=("on", "off", "no-interp"), help="Inject timed mouse movement on the guest")
    args = parser.parse_args()
    if args.fake_natpmp and not args.invite:
        parser.error("--fake-natpmp requires --invite")
    if args.invite and (args.transport != "enet" or args.players != 2 or args.address or args.startup):
        parser.error("--invite uses two ENet processes and a loopback STUN fixture")
    if args.link and (args.transport != "enet" or args.address):
        parser.error("--link simulates a loopback ENet connection")
    if not 0 <= args.delay_ms <= 500:
        parser.error("--delay-ms must be between 0 and 500")
    if args.lobby and (args.players != 2 or args.mode != "arena" or args.bots or args.vehicles != "off" or args.compare_only):
        parser.error("--lobby uses a two-player Arena duel")
    desync = "final" if args.final_desync else ("play" if args.desync else None)
    if args.final_desync and (args.mode != "arena" or args.bots or args.vehicles != "off"):
        parser.error("The final mismatch fixture uses a standard Arena duel")
    if args.players != 2 and (desync or args.startup):
        parser.error("The fault tests use two players")
    if args.vehicles != "off" and (args.mode != "arena" or args.players != 2 or args.bots):
        parser.error("The mini-vehicle test uses two human players in Arena")
    if args.mode in SURVIVAL_MODES and args.players != 2 and not args.bots:
        parser.error("The scripted Assassination and Top Agent tests need two human players")
    if args.mode in ASSAULT_MODES and (args.players != 2 or args.bots):
        parser.error("The scripted Demolition and Protection tests need two human players")
    if args.mode in ("king-of-the-hill", "team-king-of-the-hill", "capture-the-flag", *DISC_MODES) and args.players != 2 and not args.bots:
        parser.error("The scripted objective test needs two players")
    if args.mode == "team-arena" and args.players == 3 and not args.bots:
        parser.error("The scripted team duel needs two or four players")
    if args.fps and (len(args.fps) != args.players or any(not 10 <= cap <= 1000 for cap in args.fps)):
        parser.error("Supply one render cap between 10 and 1000 for each player")
    if (args.fps or args.render_stall or args.look_preview) and (desync or args.startup not in (None, "slow")):
        parser.error("Use render pacing checks with matches that play to completion")
    characters = args.characters if args.characters is not None else [0] * args.players
    if len(characters) != args.players or any(not 0 <= choice < 29 for choice in characters):
        parser.error("Supply one character ID between 0 and 28 for each player")
    if args.compare_only:
        if args.app_executable or args.disc or args.address:
            parser.error("--compare-only accepts --logs, --delay-ms and a fault test option")
    elif not args.app_executable or not args.disc:
        parser.error("Supply the app executable and disc to run a duel")
    try:
        logs = args.logs.resolve()
        if not args.compare_only:
            run_duel(args.app_executable.resolve(), args.disc.resolve(), logs, args.delay_ms, args.address,
                     desync, args.startup, args.players, characters, args.fps, args.render_stall, args.input_delay_ticks,
                     args.look_preview, args.bots, args.mode, args.vehicles, args.transport, args.invite, args.fake_natpmp,
                     args.link, args.link_seed, args.late, args.lobby, args.plugins, tuple(args.modifier))
        if args.late:
            waited = {}
            for name in ("host", "guest"):
                ready = re.search(r"^localhost_ready round=1 tick=\d+ waited=(\d+)", (logs / f"{name}.log").read_text(errors="replace"), re.MULTILINE)
                waited[name] = int(ready[1]) if ready else -1
            print(f"First round loading waits in ticks: {waited}")
            if waited[args.late] >= waited["guest" if args.late == "host" else "host"]:
                raise RuntimeError(f"The {args.late} did not finish loading last")
        if args.lobby:
            verify_lobby(logs)
            return
        verify_logs(logs, args.delay_ms, desync, args.startup, args.players, characters, args.fps, args.render_stall,
                    args.input_delay_ticks, args.diagnostics or not args.compare_only, args.look_preview, args.bots, args.mode, args.vehicles,
                    current_run=not args.compare_only)
    except (OSError, RuntimeError) as error:
        parser.exit(1, f"{error}\nLogs are in {args.logs.resolve()}\n")


if __name__ == "__main__":
    main()
