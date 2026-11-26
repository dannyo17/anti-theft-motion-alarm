#!/usr/bin/env python3
"""
Compute false-alarm and detection rates from a trial log, and the
false-alarm reduction of the filtered detector vs. the baseline.

Trial log format (CSV, see trials_template.csv):
    trial,detector,scenario,expected,triggered,notes
    1,baseline,table_knock,no_alarm,yes,
    2,filtered,pickup,alarm,yes,

  detector : baseline | filtered   (switch on the device with serial command 'b')
  expected : alarm | no_alarm      (should this scenario trigger the alarm?)
  triggered: yes | no

Usage:
    python3 tools/analyze_trials.py trials.csv
"""

import csv
import sys
from collections import defaultdict


def yes(value: str) -> bool:
    return value.strip().lower() in ("yes", "y", "1", "true")


def main(path: str) -> int:
    stats = defaultdict(lambda: {"fp": 0, "neg": 0, "tp": 0, "pos": 0})
    by_scenario = defaultdict(lambda: [0, 0])  # (detector, scenario) -> [triggers, trials]

    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            det = row["detector"].strip().lower()
            expected_alarm = row["expected"].strip().lower() == "alarm"
            fired = yes(row["triggered"])
            s = stats[det]
            if expected_alarm:
                s["pos"] += 1
                s["tp"] += fired
            else:
                s["neg"] += 1
                s["fp"] += fired
            key = (det, row["scenario"].strip())
            by_scenario[key][0] += fired
            by_scenario[key][1] += 1

    if not stats:
        print("no trials found")
        return 1

    print(f"{'detector':<10} {'trials':>6} {'false alarms':>14} {'FA rate':>8} {'detected':>10} {'det. rate':>9}")
    for det, s in sorted(stats.items()):
        fa_rate = s["fp"] / s["neg"] if s["neg"] else float("nan")
        det_rate = s["tp"] / s["pos"] if s["pos"] else float("nan")
        print(f"{det:<10} {s['neg'] + s['pos']:>6} {s['fp']:>6}/{s['neg']:<7} {fa_rate:>8.1%} "
              f"{s['tp']:>4}/{s['pos']:<5} {det_rate:>9.1%}")

    print("\nper scenario (triggers / trials):")
    for (det, scen), (fired, n) in sorted(by_scenario.items()):
        print(f"  {det:<10} {scen:<22} {fired}/{n}")

    b, f = stats.get("baseline"), stats.get("filtered")
    if b and f and b["neg"] and f["neg"] and b["fp"]:
        reduction = 1 - (f["fp"] / f["neg"]) / (b["fp"] / b["neg"])
        print(f"\nfalse-alarm reduction (filtered vs baseline): {reduction:.0%}")
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(__doc__)
        sys.exit(2)
    sys.exit(main(sys.argv[1]))
