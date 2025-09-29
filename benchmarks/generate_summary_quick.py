#!/usr/bin/env python3
"""
Generate quick CSV summary from bench results (Python)

Replaces the original PowerShell script behavior:
- Accepts optional directory argument; auto-detects common result directories if not provided
- Produces summary_quick.csv and summary_quick_failures.txt in the chosen directory
- Handles both .json files and .stdout files (extracts JSON from stdout when needed)
"""
import argparse
import glob
import json
import os
import re
import sys
from typing import Optional

POSSIBLE_DIRS = ["./bench_results_subset_quick", "./bench_results_subset", "./bench_results"]
OUT_CSV_NAME = "summary_quick.csv"
OUT_FAIL_NAME = "summary_quick_failures.txt"

RE_MAIN = re.compile(r"_t(?P<threads>\d+)_s(?P<size>\d+)_(?P<scenario>[^_]+)_(?P<strategy>[^_]+)_r(?P<repeat>\d+)\.(json|stdout)$")
RE_FALLBACK = re.compile(r"_t(?P<threads>\d+)_s(?P<size>\d+)_(?P<rest>.+)\.(json|stdout)$")

def find_dir(provided: Optional[str]) -> Optional[str]:
    if provided and os.path.isdir(provided):
        return provided
    for d in POSSIBLE_DIRS:
        if os.path.isdir(d):
            return d
    return None

def extract_json_from_text(text: str) -> Optional[str]:
    first = text.find("{")
    last = text.rfind("}")
    if first == -1 or last == -1 or last < first:
        return None
    return text[first:last+1]

def safeget(obj, prop):
    if obj is None:
        return None
    if isinstance(obj, dict) and prop in obj:
        return obj[prop]
    return None

def format_val(v):
    if v is None:
        return ""
    if isinstance(v, float):
        return str(v).replace(",", ".")
    return str(v)

def process_file(path: str, out_csv_path: str, out_fail_path: str):
    name = os.path.basename(path)
    m = RE_MAIN.search(name)
    if not m:
        m = RE_FALLBACK.search(name)

    threads = m.group("threads") if m and m.groupdict().get("threads") else ""
    size = m.group("size") if m and m.groupdict().get("size") else ""
    scenario = m.group("scenario") if m and m.groupdict().get("scenario") else (m.group("rest") if m and m.groupdict().get("rest") else "")
    strategy = m.group("strategy") if m and m.groupdict().get("strategy") else ""

    try:
        with open(path, "r", encoding="utf-8") as f:
            text = f.read()
    except Exception:
        with open(out_fail_path, "a", encoding="utf-8") as ff:
            ff.write(f"{name} - READ_ERROR\n")
        with open(out_csv_path, "a", encoding="utf-8") as cf:
            cf.write(f"{name},{threads},{size},{scenario},{strategy},READ_ERROR,,,,,,,\n")
        return

    if name.lower().endswith(".stdout"):
        json_text = extract_json_from_text(text)
        if not json_text:
            with open(out_fail_path, "a", encoding="utf-8") as ff:
                ff.write(f"{name} - NO_JSON_IN_STDOUT\n")
            with open(out_csv_path, "a", encoding="utf-8") as cf:
                cf.write(f"{name},{threads},{size},{scenario},{strategy},NO_JSON_IN_STDOUT,,,,,,,\n")
            return
    else:
        json_text = text

    try:
        parsed = json.loads(json_text)
    except Exception:
        with open(out_fail_path, "a", encoding="utf-8") as ff:
            ff.write(f"{name} - PARSE_ERROR\n")
        with open(out_csv_path, "a", encoding="utf-8") as cf:
            cf.write(f"{name},{threads},{size},{scenario},{strategy},PARSE_ERROR,,,,,,,\n")
        return

    total_time = safeget(parsed, "total_time_s") or safeget(parsed, "total_time")
    throughput = safeget(parsed, "throughput_ops_per_s") or safeget(parsed, "throughput")

    avg = median = p95 = p99 = maxv = None
    if isinstance(parsed, dict) and "latencies" in parsed:
        lat = parsed["latencies"]
        avg = safeget(lat, "avg_ns")
        median = safeget(lat, "median_ns")
        p95 = safeget(lat, "p95_ns")
        p99 = safeget(lat, "p99_ns")
        maxv = safeget(lat, "max_ns")

    total_time_s = format_val(total_time)
    throughput_s = format_val(throughput)
    avg_s = format_val(avg)
    median_s = format_val(median)
    p95_s = format_val(p95)
    p99_s = format_val(p99)
    max_s = format_val(maxv)

    line = f"{name},{threads},{size},{scenario},{strategy},{total_time_s},{throughput_s},{avg_s},{median_s},{p95_s},{p99_s},{max_s}\n"
    with open(out_csv_path, "a", encoding="utf-8") as cf:
        cf.write(line)

def main():
    parser = argparse.ArgumentParser(description="Generate quick summary CSV from bench results (Python)")
    parser.add_argument("dir", nargs="?", default="")
    args = parser.parse_args()

    target = find_dir(args.dir or None)
    if not target:
        print(f"Output directory not found and none of the default directories exist: {', '.join(POSSIBLE_DIRS)}", file=sys.stderr)
        sys.exit(1)

    out_csv = os.path.join(target, OUT_CSV_NAME)
    out_fail = os.path.join(target, OUT_FAIL_NAME)

    # write headers
    with open(out_csv, "w", encoding="utf-8") as cf:
        cf.write("filename,threads,size,scenario,strategy,total_time_s,throughput_ops_per_s,avg_ns,median_ns,p95_ns,p99_ns,max_ns\n")
    with open(out_fail, "w", encoding="utf-8") as ff:
        ff.write("")

    json_files = sorted(glob.glob(os.path.join(target, "*.json")))
    stdout_files = sorted(glob.glob(os.path.join(target, "*.stdout")))
    files = json_files + stdout_files

    for f in files:
        process_file(f, out_csv, out_fail)

    print(f"SUMMARY_WRITTEN:{out_csv}")
    print(f"FAILURES_WRITTEN:{out_fail}")

if __name__ == "__main__":
    main()