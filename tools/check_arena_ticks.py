"""Compare scripted arena matches in separate loader processes."""

from __future__ import annotations

import argparse
from itertools import zip_longest
from pathlib import Path
import subprocess
import sys


def run_trace(loader: Path, disc: Path, scenario: str, local: int, *options: str, arch: str | None = None) -> list[str]:
    command = [str(loader), str(disc), "--arena-tick-trace", scenario, str(local), *options]
    if arch:
        command = ["/usr/bin/arch", f"-{arch}", *command]
    run = subprocess.run(command, capture_output=True, text=True, errors="replace", timeout=120)
    if run.returncode != 0:
        raise RuntimeError(f"{scenario}: loader failed for slot {local}\n{run.stderr}\n{run.stdout[-2000:]}")
    trace = [line for line in run.stdout.splitlines() if line.startswith("arena_tick ")]
    if not trace:
        raise RuntimeError(f"{scenario}: loader returned no tick trace for slot {local}")
    return trace


def first_difference(first: list[str], second: list[str]) -> tuple[str, str] | None:
    for left, right in zip_longest(first, second, fillvalue="<end of trace>"):
        if left != right:
            return left, right
    return None


def starting_spawns(trace: list[str]) -> list[str]:
    return [field for line in trace if line.startswith("arena_tick 1 slot=")
            for field in line.split() if field.startswith("spawn=")]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("loader", type=Path, help="path to nf_loader_check")
    parser.add_argument("disc", type=Path, help="path to the local PS2 disc image or extracted files")
    parser.add_argument("--secondary-arch", choices=("arm64", "x86_64"),
                        help="run slot 2 under this architecture on macOS with a universal build")
    args = parser.parse_args()
    if args.secondary_arch and sys.platform != "darwin":
        parser.error("--secondary-arch requires macOS")
    loader, disc = args.loader.resolve(), args.disc.resolve()
    try:
        for scenario in ("duel", "ctf", "skirmish", "protection", "vehicle", "grapple"):
            primary = run_trace(loader, disc, scenario, 0)
            secondary = run_trace(loader, disc, scenario, 2, arch=args.secondary_arch)
            if mismatch := first_difference(primary, secondary):
                raise RuntimeError(f"{scenario}: arena simulations differ\nslot 0: {mismatch[0]}\nslot 2: {mismatch[1]}")
            ticks = sum(" match " in line for line in primary)
            print(f"{scenario}: {ticks} ticks matched across different views, draw rates, and input arrival times.")

            perturbed = run_trace(loader, disc, scenario, 2, "--arena-perturb-input", arch=args.secondary_arch)
            difference = first_difference(secondary, perturbed)
            if difference is None:
                raise RuntimeError(f"{scenario}: a one-tick input change produced no difference in simulation state")
            different_tick = next(line.split()[1] for line in difference if line.startswith("arena_tick "))
            hashes_before = [line for line in secondary if " hashes " in line]
            hashes_after = [line for line in perturbed if " hashes " in line]
            hash_difference = first_difference(hashes_before, hashes_after)
            if not hashes_before or not hashes_after or hash_difference is None:
                raise RuntimeError(f"{scenario}: state hashes missed the one-tick input change")
            detected_tick = next(line.split()[1] for line in hash_difference if line.startswith("arena_tick "))
            print(f"{scenario}: a one-tick input change diverged at tick {different_tick} (hash changed at {detected_tick}).")
            if scenario == "duel":
                other_seed = run_trace(loader, disc, scenario, 2, "--arena-perturb-seed", arch=args.secondary_arch)
                if starting_spawns(secondary) == starting_spawns(other_seed):
                    raise RuntimeError("A different match seed produced the same starting spawn assignments")
                print("duel: a different match seed changed the starting spawn assignments.")
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(error, file=sys.stderr)
        return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
