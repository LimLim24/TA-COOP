# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only

"""Compare Warlord against a supplied baseline in balanced four-game blocks."""

import argparse
import csv
from collections import Counter
from pathlib import Path
import re
import subprocess
import tempfile

PARTS = ("air", "siege", "nukes")
ROOT = Path(__file__).resolve().parents[3]


def variant(folder, name):
    """Give the challenger a separate identity and select the trial or the control."""
    source = ROOT / "brains/warlord"
    folder.mkdir()
    script = (source / "brain.lua").read_text()
    for part in PARTS:
        setting = f"more.{part} = true"
        if script.count(setting) != 1:
            raise ValueError(f"Missing switch for {part}")
        if name not in (part, "combined"):
            script = script.replace(setting, f"more.{part} = false")
    (folder / "brain.lua").write_text(script)
    manifest = (source / "oabrain.yaml").read_text()
    (folder / "oabrain.yaml").write_text(manifest.replace("id: warlord\n", f"id: trial-{name}\n"))


def report(output, seat, sides):
    """Reject stopped scripts and substitutions, keeping draws separate from timeouts."""
    for n, side in enumerate(sides, 1):
        if not re.search(rf"^brain match: seat {n} .+ level hard side {side}$", output, re.M):
            raise ValueError("Unexpected faction or level")
        if not re.search(rf"^brain match: seat {n} units .* status playing$", output, re.M):
            raise ValueError("Missing or stopped brain")
    match = re.search(r"^brain match: end tick (\d+) winner (seat [12]|none) reason (\S+)$", output, re.M)
    if not match:
        raise ValueError("Missing result")
    tick, winner, reason = match.groups()
    outcome = reason if winner == "none" else ("win" if winner == f"seat {seat}" else "loss")
    return tick, outcome


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("game", type=Path)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--maps", nargs="+", default=["Comet Catcher", "Metal Heck", "Painted Desert"])
    parser.add_argument("--seeds", type=int, nargs="+", default=[11, 23])
    parser.add_argument("--variants", nargs="+", choices=(*PARTS, "combined", "control"), default=["combined"])
    parser.add_argument("--ticks", type=int, default=54000)
    args = parser.parse_args()
    baseline = args.baseline.resolve()
    if not (baseline / "brain.lua").is_file() or not (baseline / "oabrain.yaml").is_file():
        parser.error("Supply the baseline folder containing brain.lua and oabrain.yaml")
    if not args.engine.is_file() or not args.game.is_dir():
        parser.error("Missing engine or game folder")
    args.output.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory() as temp, (args.output / "results.csv").open("x", newline="") as out:
        writer = csv.writer(out)
        writer.writerow(["variant", "map", "seed", "seat", "side", "ticks", "result", "log"])
        number = 0
        for name in dict.fromkeys(args.variants):
            trial = Path(temp) / ("trial-" + name)
            variant(trial, name)
            totals = Counter()
            for arena in args.maps:
                for seed in args.seeds:
                    for sides in ("01", "10"):
                        for seat in (1, 2):
                            folders = (trial, baseline) if seat == 1 else (baseline, trial)
                            cmd = [str(args.engine.resolve()), "--game-dir", str(args.game.resolve()),
                                   "--headless-check", "--brain-match", ",".join(map(str, folders)),
                                   "--brain-levels", "hard,hard", "--brain-sides", ",".join(sides),
                                   "--brain-map", arena, "--seed", str(seed), "--match-ticks", str(args.ticks)]
                            number += 1
                            log = args.output / f"match-{number:04}.txt"
                            run = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                                 text=True, errors="replace", check=False)
                            log.write_text(run.stdout)
                            run.check_returncode()
                            tick, result = report(run.stdout, seat, sides)
                            row = [name, arena, seed, seat, sides[seat - 1], tick, result, log.name]
                            writer.writerow(row)
                            out.flush()
                            totals[result] += 1
                            print(*row, flush=True)
            print(name, dict(totals), flush=True)


if __name__ == "__main__":
    main()
