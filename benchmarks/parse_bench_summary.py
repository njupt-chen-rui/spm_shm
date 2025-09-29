#!/usr/bin/env python3
"""
Parse bench stdout/json and produce summary.csv

Improvements over initial port:
- Accepts optional directory argument; if not provided auto-detects many common result directories
  (supports both "bench_results_subset" and "bench_results/subset" styles).
- If no configured directories found, scans top-level for any bench_results* directory that contains
  .json or .stdout files.
- When parsing a target directory, will recursively search for *.stdout and *.json files (handles nested layouts).
- Prefers parsing *.stdout (may contain JSON embedded), fallback to *.json
- Produces summary.csv in the chosen directory with the parsed metrics.
- Prints status lines: WROTE_SUMMARY:<path> or NO_PARSABLE_RESULTS_FOUND / NO_RESULTS_DIR_FOUND
"""
import argparse
import csv
import glob
import json
import os
import re
import sys
from typing import Any, Dict, List, Optional

# Candidate directories to probe (cover underscore and subdir variants)
POSSIBLE_DIRS = [
    "./bench_results_subset_quick",
    "./bench_results_subset",
    "./bench_results/subset",
    "./bench_results/baseline",
    "./bench_results",
    "./bench_results_subset_quick"
]

CSV_FIELDS = [
    "file",
    "threads",
    "size",
    "scenario",
    "strategy",
    "repeat",
    "total_time_s",
    "total_ops",
    "throughput_ops_per_s",
    "avg_latency_ns",
    "median_latency_ns",
    "p95_latency_ns",
    "p99_latency_ns",
    "max_latency_ns",
    "cpu_user_s",
    "cpu_sys_s",
    "vmrss_before_kb",
    "vmrss_after_kb",
    "latencies_count",
]

RE_PRIMARY = re.compile(
    r"_t(?P<t>\d+)_s(?P<s>\d+)_(?P<scenario>.+)_(?P<strategy>numeric|fixed)_r(?P<r>\d+)\.(stdout|json)$",
    re.IGNORECASE,
)
RE_FALLBACK = re.compile(r"_t(?P<t>\d+)_s(?P<s>\d+)_(?P<rest>.+)\.(stdout|json)$", re.IGNORECASE)


def find_dir(provided: Optional[str]) -> Optional[str]:
    # If explicit provided path and exists, return it
    if provided:
        if os.path.isdir(provided):
            return provided
        return None

    # First check well-known candidates
    for d in POSSIBLE_DIRS:
        if os.path.isdir(d):
            return d

    # Fallback: search for any top-level directory that starts with "bench_results"
    for entry in sorted(os.listdir(".")):
        if entry.lower().startswith("bench_results") and os.path.isdir(entry):
            # ensure it contains some json/stdout files (recursively)
            for root, _, files in os.walk(entry):
                for fn in files:
                    if fn.lower().endswith(".json") or fn.lower().endswith(".stdout"):
                        return entry
    return None


def extract_json_from_text(text: str) -> Optional[str]:
    first = text.find("{")
    last = text.rfind("}")
    if first == -1 or last == -1 or last < first:
        return None
    return text[first : last + 1]


def safe_get(obj: Dict[str, Any], key: str):
    if not isinstance(obj, dict):
        return None
    return obj.get(key, None)


def parse_file(path: str, is_stdout: bool) -> Optional[Dict[str, Any]]:
    """
    Robust parse: try direct JSON parse first; if that fails, attempt to extract a JSON
    substring from the file text (useful when stdout was saved into a .json file).
    """
    name = os.path.basename(path)
    try:
        with open(path, "r", encoding="utf-8") as f:
            text = f.read()
    except Exception:
        return None

    parsed = None

    # 1) Try direct JSON parse of whole file (covers normal .json outputs)
    try:
        parsed = json.loads(text)
    except Exception:
        parsed = None

    # 2) If direct parse failed, try extracting JSON object from text (covers stdout-in-json files)
    if parsed is None:
        json_text = extract_json_from_text(text)
        if not json_text:
            return None
        try:
            parsed = json.loads(json_text)
        except Exception:
            return None

    # At this point we have a parsed JSON object
    m = RE_PRIMARY.search(name)
    if m:
        threads = m.group("t")
        size = m.group("s")
        scenario = m.group("scenario")
        strategy = m.group("strategy")
        repeat = m.group("r")
    else:
        m2 = RE_FALLBACK.search(name)
        threads = m2.group("t") if m2 else ""
        size = m2.group("s") if m2 else ""
        scenario = m2.group("rest") if m2 else ""
        strategy = ""
        repeat = ""

    def as_type(v, t):
        try:
            if v is None:
                return None
            if t is int:
                return int(v)
            if t is float:
                return float(v)
            return v
        except Exception:
            return None

    row = {
        "file": name,
        "threads": threads,
        "size": size,
        "scenario": scenario,
        "strategy": strategy,
        "repeat": repeat,
        "total_time_s": as_type(safe_get(parsed, "total_time_s"), float),
        "total_ops": as_type(safe_get(parsed, "total_ops"), int),
        "throughput_ops_per_s": as_type(safe_get(parsed, "throughput_ops_per_s"), float),
        "avg_latency_ns": as_type(safe_get(parsed, "avg_latency_ns"), float),
        "median_latency_ns": as_type(safe_get(parsed, "median_latency_ns"), float),
        "p95_latency_ns": as_type(safe_get(parsed, "p95_latency_ns"), float),
        "p99_latency_ns": as_type(safe_get(parsed, "p99_latency_ns"), float),
        "max_latency_ns": as_type(safe_get(parsed, "max_latency_ns"), float),
        "cpu_user_s": as_type(safe_get(parsed, "cpu_user_s"), float),
        "cpu_sys_s": as_type(safe_get(parsed, "cpu_sys_s"), float),
        "vmrss_before_kb": as_type(safe_get(parsed, "vmrss_before_kb"), int),
        "vmrss_after_kb": as_type(safe_get(parsed, "vmrss_after_kb"), int),
        "latencies_count": as_type(safe_get(parsed, "latencies_count"), int),
    }
    return row


def gather_sources(target_dir: str):
    # Try non-recursive first, then recursive if nothing found
    stdout_files = sorted(glob.glob(os.path.join(target_dir, "*.stdout")))
    json_files = sorted(glob.glob(os.path.join(target_dir, "*.json")))

    if not stdout_files and not json_files:
        # recursive search
        stdout_files = sorted(glob.glob(os.path.join(target_dir, "**", "*.stdout"), recursive=True))
        json_files = sorted(glob.glob(os.path.join(target_dir, "**", "*.json"), recursive=True))

    return stdout_files, json_files


def main():
    parser = argparse.ArgumentParser(description="Parse bench stdout/json and produce summary.csv")
    parser.add_argument("dir", nargs="?", default="")
    args = parser.parse_args()

    target_dir = find_dir(args.dir or "")
    if not target_dir:
        print("NO_RESULTS_DIR_FOUND")
        sys.exit(1)

    stdout_files, json_files = gather_sources(target_dir)

    if stdout_files:
        sources = stdout_files
        is_stdout = True
    elif json_files:
        sources = json_files
        is_stdout = False
    else:
        print("NO_PARSABLE_RESULTS_FOUND")
        return

    rows: List[Dict[str, Any]] = []
    for path in sources:
        parsed = parse_file(path, is_stdout)
        if parsed:
            rows.append(parsed)

    if rows:
        # sort by threads,size,scenario,strategy,repeat (string sort is ok)
        rows.sort(key=lambda r: (r.get("threads", ""), r.get("size", ""), r.get("scenario", ""), r.get("strategy", ""), r.get("repeat", "")))
        out_csv = os.path.join(target_dir, "summary.csv")
        try:
            with open(out_csv, "w", newline="", encoding="utf-8") as f:
                writer = csv.DictWriter(f, fieldnames=CSV_FIELDS)
                writer.writeheader()
                for r in rows:
                    # ensure all keys present
                    out_row = {k: ("" if r.get(k) is None else r.get(k)) for k in CSV_FIELDS}
                    writer.writerow(out_row)
            print(f"WROTE_SUMMARY:{out_csv}")
            # print first 20 rows to stdout similar to PS1 behavior
            for r in rows[:20]:
                print(r)
        except Exception:
            print("NO_PARSABLE_RESULTS_FOUND")
    else:
        print("NO_PARSABLE_RESULTS_FOUND")


if __name__ == "__main__":
    main()