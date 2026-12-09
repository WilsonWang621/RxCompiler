#!/usr/bin/env python3
"""Run the official optimization tests and score the REIMU cycles."""

import argparse
from collections import defaultdict
import csv
import json
import math
from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parents[1]
BASELINE = ROOT / "benchmarks" / "rv32-v1.csv"
RUST_LEVELS = ("0", "1", "2", "3", "s", "z")


def input_key(row):
    return row["testcase"], int(row["io"]), row["input"]


def run_optimization_tests():
    command = [
        "make", "--no-print-directory", "test", "STAGE=optimization",
        "FILTER=official:optimization", "VERBOSE=true", "RUN_TIMEOUT=60",
        "BUILD=$(RUNTIME_BUILD)",  # Reuse the compiler from make build.
    ]
    report = None
    with subprocess.Popen(command, cwd=ROOT, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True) as process:
        for line in process.stdout:
            print(line, end="", flush=True)
            if line.startswith("report: "):
                report = ROOT / line[len("report: "):].strip()
        status = process.wait()
    if status:
        raise ValueError(f"official optimization tests failed (make exited {status})")
    if report is None:
        raise ValueError("official optimization tests did not produce a cycle report")
    return report


def read_report(path):
    report = json.loads(path.read_text())
    if report["metric"] != "REIMU Total cycles":
        raise ValueError("expected a REIMU Total cycles report")
    cycles = {}
    for row in report["runs"]:
        key = input_key(row)
        count = row["cycles"]
        if key in cycles or type(count) is not int or count <= 0:
            raise ValueError(f"duplicate input or invalid cycle count for {key}")
        cycles[key] = count
    if sum(cycles.values()) != report["total_cycles"]:
        raise ValueError("report total does not match the per-input cycle counts")
    return cycles


def compare(cycles):
    with BASELINE.open(newline="") as file:
        baseline = list(csv.DictReader(file))
    expected = {input_key(row) for row in baseline}
    if cycles.keys() != expected:
        missing = len(expected - cycles.keys())
        extra = len(cycles.keys() - expected)
        raise ValueError(f"report differs from the v1 input set ({missing} missing, {extra} extra)")

    cases = defaultdict(list)
    for row in baseline:
        cases[row["testcase"]].append(row)

    print("| Testcase | v1 cycles | Current cycles | Current vs. v1 | Best Rust level | Rust / current |")
    print("| --- | ---: | ---: | ---: | ---: | ---: |")
    ratios = []
    for testcase, rows in cases.items():
        first = sum(int(row["rx_cycles"]) for row in rows)
        current = sum(cycles[input_key(row)] for row in rows)
        rust, level = min(
            (sum(int(row[f"rust_{level}"]) for row in rows), level)
            for level in RUST_LEVELS
            if all(row[f"rust_{level}"] for row in rows)
        )
        ratio = rust / current
        ratios.append(ratio)
        name = testcase.split(":", 2)[-1].split("/", 1)[0]
        print(f"| {name} | {first:,} | {current:,} | {current / first - 1:+.2%} | {level} | {ratio:.6f} |")

    score = math.exp(math.fsum(math.log(ratio) for ratio in ratios) / len(ratios))
    print(f"\nScore: {score:.6f}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path, nargs="?",
                        help="path to an existing optimization-cycles.json")
    args = parser.parse_args()
    try:
        report = args.report if args.report is not None else run_optimization_tests()
        compare(read_report(report))
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(1, f"Cannot score report: {error}\n")


if __name__ == "__main__":
    main()
