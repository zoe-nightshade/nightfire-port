"""Run a Skyrail Arena duel and rematch between two desktop app processes."""

from __future__ import annotations

import argparse
from ipaddress import IPv4Address
from itertools import zip_longest
from pathlib import Path
import re
import socket
import subprocess
import time


def run_duel(exe: Path, disc: Path, logs: Path, delay_ms: int, address: IPv4Address | None) -> None:
    bind_address = str(address) if address else "127.0.0.1"
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
        listener.bind((bind_address, 0))
        port = str(listener.getsockname()[1])
    endpoint = f"{bind_address}:{port}" if address else port
    logs.mkdir(parents=True, exist_ok=True)
    config = logs / "nightfire-test.ini"
    config.write_text("[ui]\nskip_intro_videos=true\n")
    base = [str(exe), "--disc", str(disc), "--config", str(config), "--novsync", "--height", "480"]
    peers = [
        ("host", ["--arena-host", endpoint, "--arena-test-duel", "--arena-seed", "0x52cb9df2", "--width", "640"]),
        ("guest", ["--arena-join", endpoint, "--arena-delay-ms", str(delay_ms), "--width", "800", "--fov", "72"]),
    ]
    processes: list[tuple[str, subprocess.Popen]] = []
    try:
        for peer, args in peers:
            with (logs / f"{peer}.log").open("w") as output:
                processes.append((peer, subprocess.Popen(base + args, stdout=output, stderr=subprocess.STDOUT)))
        deadline = time.monotonic() + 100
        while any(proc.poll() is None for _, proc in processes):
            for peer, proc in processes:
                if proc.poll() not in (None, 0):
                    raise RuntimeError(f"{peer} exited with {proc.returncode}")
            if time.monotonic() >= deadline:
                raise RuntimeError("Desktop Arena duel timed out")
            time.sleep(0.1)
        for peer, proc in processes:
            if proc.returncode != 0:
                raise RuntimeError(f"{peer} exited with {proc.returncode}")
    finally:
        for _, proc in processes:
            if proc.poll() is None:
                proc.kill()
                proc.wait()

    print(f"Ran both instances using {bind_address}:{port}")


def verify_logs(logs: Path, delay_ms: int) -> None:
    runs = [(logs / f"{peer}.log").read_text(errors="replace") for peer in ("host", "guest")]
    traces = [re.findall(r"localhost_tick [^\r\n]+", run) for run in runs]
    if not all(traces):
        raise RuntimeError("Missing Arena tick trace")
    for host, guest in zip_longest(*traces):
        if host != guest:
            raise RuntimeError(f"Arena simulations diverged\nhost  {host}\nguest {guest}")
    results = [re.findall(r"localhost_result [^\r\n]+", run) for run in runs]
    if results[0] != results[1] or len(results[0]) != 2:
        raise RuntimeError(f"Expected matching results for two rounds, got {results}")
    for run in runs:
        if re.findall(r"localhost_round (\d+)", run) != ["1", "2"]:
            raise RuntimeError("The rematch did not start exactly one new round")
        if run.count("localhost_rematch_requested round=1") != 1:
            raise RuntimeError("Each player must request a rematch once")
        if "localhost_main_menu rounds=2" not in run:
            raise RuntimeError("Both players must return to the main menu")
    if "The other player left the Arena match." not in runs[1]:
        raise RuntimeError("The guest did not detect the departed host")
    waits = [re.findall(r"localhost_waits (\d+)", run) for run in runs]
    if any(len(peer) != 2 for peer in waits) or (delay_ms > 0 and any(int(n) == 0 for n in waits[0])):
        raise RuntimeError("The delayed peer did not exercise the simulation wait")
    print(f"{len(traces[0])} identical ticks across two rounds with {delay_ms} ms guest input delay")
    for i, result in enumerate(results[0]):
        print(f"Round {i + 1}: {result} (waited {waits[0][i]} host / {waits[1][i]} guest ticks)")
    print("Both instances returned to the main menu after the host left.")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app_executable", type=Path, nargs="?")
    parser.add_argument("disc", type=Path, nargs="?")
    parser.add_argument("--logs", type=Path, required=True)
    parser.add_argument("--delay-ms", type=int, default=110)
    parser.add_argument("--address", type=IPv4Address, help="IPv4 address assigned to this machine for a two-process test")
    parser.add_argument("--compare-only", action="store_true", help="Compare existing host.log and guest.log")
    args = parser.parse_args()
    if not 0 <= args.delay_ms <= 500:
        parser.error("--delay-ms must be between 0 and 500")
    if args.compare_only:
        if args.app_executable or args.disc or args.address:
            parser.error("--compare-only only needs --logs and --delay-ms")
    elif not args.app_executable or not args.disc:
        parser.error("Supply the app executable and disc to run a duel")
    try:
        logs = args.logs.resolve()
        if not args.compare_only:
            run_duel(args.app_executable.resolve(), args.disc.resolve(), logs, args.delay_ms, args.address)
        verify_logs(logs, args.delay_ms)
    except (OSError, RuntimeError) as error:
        parser.exit(1, f"{error}\nLogs are in {args.logs.resolve()}\n")


if __name__ == "__main__":
    main()
