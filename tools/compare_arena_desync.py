#!/usr/bin/env python3
"""Compares the arena_desync_state lines of two players' logs and shows the first values that differ."""
from __future__ import annotations

import argparse
from pathlib import Path

Key = tuple[int, int, int]  # round, tick, slot


def read_states(text: str) -> dict[Key, dict[str, str]]:
    states = {}
    for line in text.splitlines():
        if not line.startswith("arena_desync_state "):
            continue
        fields = dict(word.split("=", 1) for word in line.split()[1:])
        key = int(fields.pop("round")), int(fields.pop("tick")), int(fields.pop("slot"))
        states.setdefault(key, {}).update(fields)  # Long states continue on more lines.
    return states


def differences(a: dict[Key, dict[str, str]], b: dict[Key, dict[str, str]]) -> dict[Key, dict[str, tuple[str, str]]]:
    """Fields that differ for each tick and slot present in both logs. A missing field is zero."""
    result = {}
    for key in sorted(a.keys() & b.keys()):
        names = dict.fromkeys([*a[key], *b[key]])
        fields = {name: (a[key].get(name, "0"), b[key].get(name, "0")) for name in names
                  if a[key].get(name, "0") != b[key].get(name, "0")}
        if fields:
            result[key] = fields
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("first", type=Path)
    parser.add_argument("second", type=Path)
    parser.add_argument("--all", action="store_true", help="Show every differing tick instead of only the first")
    args = parser.parse_args()
    a, b = (read_states(path.read_text(encoding="utf-8", errors="replace")) for path in (args.first, args.second))
    shared = sorted(a.keys() & b.keys())
    if not shared:
        print(f"No common ticks to compare ({len(a)} and {len(b)} states).")
        return 2
    print(f"Compared ticks {min(key[1] for key in shared)} to {max(key[1] for key in shared)}.")
    different = differences(a, b)
    if not different:
        print("The player values are identical.")
        return 0
    first = min(key[:2] for key in different)
    if first == min(key[:2] for key in shared):
        print("The first common tick already differs, so the cause may be earlier.")
    for (round_number, tick, slot), fields in different.items():
        if not args.all and (round_number, tick) != first:
            break
        print(f"round {round_number}, tick {tick}, player {slot}:")
        for name, (left, right) in fields.items():
            print(f"  {name}: {left} | {right}")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
