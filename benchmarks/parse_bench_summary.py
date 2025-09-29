#!/usr/bin/env python3
"""
Parse bench stdout/json and produce summary.csv (robust)

Improvements:
- Handles cases where .json contains non-JSON text (e.g. "Finished -") and stdout is empty.
- For each run (grouped by basename/stem), tries to parse JSON; on failure uses .meta (if present)
  to produce a CSV row indicating PARSE_ERROR, and logs failures to summary_parse_failures.txt.
- Recursively searches the target directory for .json/.stdout/.meta files and supports multiple layouts.
"""
import argparse
import csv
import glob
import json
import os
import re
import sys
from typing import Any, Dict, List, Optional, Tuple, Set

POSSIBLE_DIRS = [
    "./bench_results_subset_quick",
    "./bench_results_subset",
    "./bench_results/subset",
    "./bench_results",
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
    r"_t(?P<t>\d+)_s(?P<s>\d+)_(?P<scenario>.+?)_(?P<strategy>numeric|fixed)_r(?P<r>\d+)\.(json|stdout)$",
    re.IGNORECASE,
)
RE_FALLBACK = re.compile(r"_t(?P<t>\d+)_s(?P<s>\d+)_(?P<rest>.+?)\.(json|stdout)$", re.IGNORECASE)


def find_dir(provided: Optional[str]) -> Optional[str]:
    if provided:
        p = provided
        if os.path.isdir(p):
            return p
        return None
    for d in POSSIBLE_DIRS:
        if os.path.isdir(d):
            return d
    # fallback: find any top-level bench_results* dir containing json/stdout/meta
    for entry in sorted(os.listdir(".")):
        if entry.lower().startswith("bench_results") and os.path.isdir(entry):
            for root, _, files in os.walk(entry):
                for fn in files:
                    if fn.lower().endswith((".json", ".stdout", ".meta")):
                        return entry
    return None


def extract_json_from_text(text: str) -> Optional[str]:
    first = text.find("{")
    last = text.rfind("}")
    if first == -1 or last == -1 or last < first:
        return None
    return text[first : last + 1]


def safe_get(obj: Any, key: str):
    if not isinstance(obj, dict):
        return None
    return obj.get(key, None)


def read_meta(meta_path: str) -> Dict[str, str]:
    data: Dict[str, str] = {}
    try:
        with open(meta_path, "r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if not line or "=" not in line:
                    continue
                k, v = line.split("=", 1)
                data[k.strip()] = v.strip()
    except Exception:
        pass
    return data


def parse_json_text(json_text: str) -> Optional[Dict[str, Any]]:
    try:
        return json.loads(json_text)
    except Exception:
        return None


def parse_run(basepath: str, target_dir: str) -> Tuple[Optional[Dict[str, Any]], Optional[str]]:
    """
    Given a basename (without extension) and the target_dir, attempt to find and parse a JSON result.
    Returns (row_dict, failure_reason). If parsed row_dict is not None -> success.
    If not parsed but meta exists, return None and failure_reason describing reason (meta will be used).
    """
    json_path = os.path.join(target_dir, basepath + ".json")
    stdout_path = os.path.join(target_dir, basepath + ".stdout")
    meta_path = os.path.join(target_dir, basepath + ".meta")
    stderr_path = os.path.join(target_dir, basepath + ".stderr")

    text = None
    parsed = None

    # 1) Try direct JSON file
    if os.path.isfile(json_path):
        try:
            with open(json_path, "r", encoding="utf-8") as f:
                text = f.read()
        except Exception:
            text = None
        if text:
            parsed = parse_json_text(text)
            if parsed is not None:
                return parsed, None  # success
    # 2) If not parsed, try stdout file (may contain JSON)
    if os.path.isfile(stdout_path):
        try:
            with open(stdout_path, "r", encoding="utf-8") as f:
                text = f.read()
        except Exception:
            text = None
        if text:
            jtxt = extract_json_from_text(text)
            if jtxt:
                parsed = parse_json_text(jtxt)
                if parsed is not None:
                    return parsed, None

    # 3) If still not parsed, try to extract JSON from json_path text (in case json_path had extra text)
    if text is not None and parsed is None:
        jtxt = extract_json_from_text(text)
        if jtxt:
            parsed = parse_json_text(jtxt)
            if parsed is not None:
                return parsed, None

    # 4) No parseable JSON. If meta exists, return failureReason so caller can produce PARSE_ERROR row
    if os.path.isfile(meta_path):
        return None, "PARSE_ERROR_META_PRESENT"
    # 5) If no meta, but stderr exists, report parse error with stderr info
    if os.path.isfile(stderr_path):
        try:
            with open(stderr_path, "r", encoding="utf-8") as f:
                serr = f.read().strip().splitlines()[:20]
            reason = "PARSE_ERROR_STDERR:" + (" | ".join(s.strip() for s in serr) if serr else "STDERR_EMPTY")
        except Exception:
            reason = "PARSE_ERROR_STDERR"
        return None, reason

    return None, "NO_JSON_NO_META"


def make_row_from_parsed(name: str, parsed: Dict[str, Any]) -> Dict[str, Any]:
    # attempt to extract fields as in original script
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
        "threads": parsed.get("threads", "") if isinstance(parsed, dict) else "",
        "size": parsed.get("size", "") if isinstance(parsed, dict) else "",
        "scenario": parsed.get("scenario", "") if isinstance(parsed, dict) else "",
        "strategy": parsed.get("name_strategy", "") if isinstance(parsed, dict) else "",
        "repeat": parsed.get("repeat", ""),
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


def make_row_from_meta(name: str, meta: Dict[str, str], failure_tag: str) -> Dict[str, Any]:
    # Build a CSV row from meta information and mark PARSE_ERROR in total_time_s
    row = {
        "file": name,
        "threads": meta.get("threads", ""),
        "size": meta.get("size", ""),
        "scenario": meta.get("scenario", ""),
        "strategy": meta.get("strategy", ""),
        "repeat": "",
        "total_time_s": failure_tag,
        "total_ops": "",
        "throughput_ops_per_s": "",
        "avg_latency_ns": "",
        "median_latency_ns": "",
        "p95_latency_ns": "",
        "p99_latency_ns": "",
        "max_latency_ns": "",
        "cpu_user_s": "",
        "cpu_sys_s": "",
        "vmrss_before_kb": "",
        "vmrss_after_kb": "",
        "latencies_count": "",
    }
    return row


def main():
    parser = argparse.ArgumentParser(description="Parse bench stdout/json and produce summary.csv (robust)")
    parser.add_argument("dir", nargs="?", default="")
    args = parser.parse_args()

    target_dir = find_dir(args.dir or "")
    if not target_dir:
        print("NO_RESULTS_DIR_FOUND")
        sys.exit(1)

    # collect unique basenames (without extension) for files under target_dir (non-recursive top level and recursive)
    patterns = ["**/*.json", "**/*.stdout", "**/*.meta", "**/*.stderr"]
    basenames: Set[str] = set()
    for pat in patterns:
        for p in glob.glob(os.path.join(target_dir, pat), recursive=True):
            name = os.path.basename(p)
            stem = os.path.splitext(name)[0]
            basenames.add(stem)

    if not basenames:
        print("NO_PARSABLE_RESULTS_FOUND")
        return

    rows: List[Dict[str, Any]] = []
    failures: List[str] = []
    for stem in sorted(basenames):
        parsed, reason = parse_run(stem, target_dir)
        name = stem + ".json" if os.path.exists(os.path.join(target_dir, stem + ".json")) else stem
        if parsed is not None:
            row = make_row_from_parsed(name, parsed)
            rows.append(row)
        else:
            # try to read meta and produce PARSE_ERROR row
            meta_path = os.path.join(target_dir, stem + ".meta")
            if os.path.isfile(meta_path):
                meta = read_meta(meta_path)
                row = make_row_from_meta(stem + ".meta", meta, "PARSE_ERROR")
                rows.append(row)
                failures.append(f"{stem}: PARSE_ERROR (meta present)")
            else:
                # No meta; record failure row with minimal info
                row = make_row_from_meta(stem + ".unknown", {}, reason or "PARSE_ERROR")
                rows.append(row)
                failures.append(f"{stem}: {reason}")

    # write CSV
    out_csv = os.path.join(target_dir, "summary.csv")
    out_fail = os.path.join(target_dir, "summary_parse_failures.txt")
    try:
        with open(out_csv, "w", newline="", encoding="utf-8") as f:
            writer = csv.DictWriter(f, fieldnames=CSV_FIELDS)
            writer.writeheader()
            for r in rows:
                out_row = {k: ("" if r.get(k) is None else r.get(k)) for k in CSV_FIELDS}
                writer.writerow(out_row)
        # write failures
        with open(out_fail, "w", encoding="utf-8") as ff:
            for l in failures:
                ff.write(l + "\n")
        print(f"WROTE_SUMMARY:{out_csv}")
        print(f"FAILURES_WRITTEN:{out_fail}")
        # print first 20 rows for quick check
        for r in rows[:20]:
            print(r)
    except Exception:
        print("NO_PARSABLE_RESULTS_FOUND")


if __name__ == "__main__":
    main()