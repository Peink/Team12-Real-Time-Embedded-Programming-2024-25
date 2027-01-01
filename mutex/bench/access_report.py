"""Check the local lock's access CSV and optional independent position measurements."""

import argparse
import csv
import json
import sys
from collections import defaultdict
from itertools import groupby
from pathlib import Path

TRACE = "seq,mode,event,at_us,due_us,ok".split(",")
PROBE = "seq,drive_release_us,unlocked_us,drive_relock_us,locked_us".split(",")


def rows(path, header):
    with path.open(encoding="utf-8-sig", newline="") as source:
        reader = csv.reader(source, strict=True)
        if next(reader, None) != header:
            raise ValueError(f"{path}: expected {','.join(header)}")
        for row in reader:
            if len(row) != len(header):
                raise ValueError(f"{path}:{reader.line_num}: invalid column count")
            yield row


def number(value):
    if not value.isascii() or not value.isdecimal() or len(value) > 19 or int(value) >= 2**63:
        raise ValueError("Expected a nonnegative 64-bit integer")
    return int(value)


def summary(samples):
    values = sorted(samples)
    n = len(values)
    return {"n": n, "min": values[0] if n else None,
            "p95": values[(95 * n + 99) // 100 - 1] if n else None,
            "p99": values[(99 * n + 99) // 100 - 1] if n else None,
            "max": values[-1] if n else None}


def measurements(path):
    """Only compare timestamps within the external instrument's clock."""
    result = {}
    last_seq, last_time = 0, -1
    for seq, *timestamps in rows(path, PROBE):
        seq = number(seq)
        if seq <= last_seq:
            raise ValueError("Probe sequence numbers must increase")
        last_seq = seq
        times = [number(t) if t else None for t in timestamps]
        for value in times:
            if value is not None:
                if value < last_time:
                    raise ValueError(f"Probe timestamps out of order at cycle {seq}")
                last_time = value
        result[seq] = times
    return result


def analyze(args):
    probe = measurements(args.physical) if args.physical else {}
    issues = defaultdict(list)
    metrics = {"release_latency_us": [], "relock_delta_us": []}
    if args.physical:
        metrics.update(unlock_motion_us=[], lock_motion_us=[])
    mode = hold = None
    count = stopped = failures = 0
    last_time = -1
    cycles = []
    for seq, records in groupby(rows(args.trace, TRACE), key=lambda row: number(row[0])):
        count += 1
        if seq != count:
            raise ValueError(f"Expected consecutive cycle {count}, got {seq}")
        cycle = {"seq": seq}
        grant = due = None
        released = False
        previous = None
        complete = False
        for _, kind, event, raw_time, raw_due, ok in records:
            at, deadline = number(raw_time), number(raw_due)
            if kind not in ("gpio", "simulate") or (mode and kind != mode):
                raise ValueError(f"Invalid or mixed mode at cycle {seq}")
            if args.physical and kind != "gpio":
                raise ValueError("External measurements require a GPIO trace")
            mode = kind
            if at < last_time or ok not in ("0", "1") or complete:
                raise ValueError(f"Invalid timestamp, status or extra event at cycle {seq}")
            last_time = at
            if previous is None:
                if event != "grant" or ok != "1" or deadline <= at:
                    raise ValueError(f"Missing or invalid grant at cycle {seq}")
                grant, due = at, deadline
                if not 100_000 <= due - grant <= 10_000_000 or (hold and hold != due - grant):
                    raise ValueError("Invalid or inconsistent hold time")
                hold = due - grant
            elif due != deadline:
                raise ValueError(f"Deadline changed at cycle {seq}")
            elif event == "release" and previous == "grant":
                released = ok == "1"
                latency = at - grant
                if latency > args.release_ms * 1000 or at >= due:
                    issues["late_release"].append(seq)
                if released:
                    cycle["release_latency_us"] = latency
            elif event in ("relock", "stop"):
                if previous == "grant":
                    issues["missing_release"].append(seq)
                complete = ok == "1"
                if complete and event == "stop":
                    stopped += 1
                    cycle["stop"] = True
                    if at - due > args.relock_ms * 1000:
                        issues["late_stop"].append(seq)
                elif complete and released:
                    delta = at - due
                    cycle["relock_delta_us"] = delta
                    if delta < 0:
                        issues["early_relock"].append(seq)
                    if delta > args.relock_ms * 1000:
                        issues["late_relock"].append(seq)
            else:
                raise ValueError(f"Unexpected event at cycle {seq}")
            if ok == "0":
                failures += 1
                issues[event + "_failed"].append(seq)
            previous = event
        if previous == "grant":
            issues["missing_release"].append(seq)
        if not complete:
            issues["no_successful_relock"].append(seq)
        if args.physical:
            times = probe.pop(seq, [None] * 4)
            for name, start, end in (("unlock", *times[:2]), ("lock", *times[2:])):
                if start is None or end is None:
                    issues["missing_" + name + "_measurement"].append(seq)
                else:
                    cycle[name + "_motion_us"] = end - start
                    if args.feedback_ms is not None and end - start > args.feedback_ms * 1000:
                        issues["late_" + name + "_motion"].append(seq)
        for key, values in metrics.items():
            if key in cycle:
                values.append(cycle[key])
        if args.cycles:
            cycles.append(cycle)
    if not count or probe:
        raise ValueError("No grants or unmatched probe measurements")
    if args.expected is not None and args.expected != count:
        issues["grant_count_mismatch"] = [f"expected {args.expected}, got {count}"]
    if not metrics["relock_delta_us"]:
        issues["no_timed_relock"] = ["no successful scheduled relock observed"]
    report = dict(mode=mode, grants=count, expected=args.expected, hold_us=hold, stop_count=stopped,
                  physical_data="external_csv" if args.physical else "not_measured",
                  output_failures=failures, issues=dict(issues), passed=not issues,
                  issue_counts={name: len(found) for name, found in issues.items()},
                  limits_ms=dict(release=args.release_ms, relock=args.relock_ms,
                                 feedback=args.feedback_ms),
                  **{name: summary(values) for name, values in metrics.items()})
    if args.cycles:
        report["cycles"] = cycles
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path, help="TEAM12_ACCESS_CSV export")
    parser.add_argument("--physical", type=Path, help="external drive and position CSV")
    parser.add_argument("--expected", type=int, help="independent count of expected grants")
    parser.add_argument("--release-ms", type=int, default=100, help="maximum software release latency")
    parser.add_argument("--relock-ms", type=int, default=100, help="maximum scheduled relock delay")
    parser.add_argument("--feedback-ms", type=int, help="optional physical motion limit")
    parser.add_argument("--cycles", action="store_true", help="include per-cycle timings")
    args = parser.parse_args(argv)
    if any(n is not None and n <= 0 for n in (
            args.expected, args.release_ms, args.relock_ms, args.feedback_ms)):
        parser.error("Limits and counts must be positive")
    if args.feedback_ms is not None and not args.physical:
        parser.error("--feedback-ms requires --physical")
    try:
        report = analyze(args)
    except (OSError, ValueError, csv.Error) as error:
        print(f"Invalid measurement: {error}", file=sys.stderr)
        return 1
    print(json.dumps(report, indent=2))
    return 0 if report["passed"] else 3


if __name__ == "__main__":
    sys.exit(main())
