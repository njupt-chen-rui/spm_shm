#!/usr/bin/env python3
"""
Analyze benchmark summary CSVs for baseline and subset and produce stats + permutation p-values.
"""
import csv
import math
import os
import random
import statistics
import sys
from typing import List, Dict, Tuple, Optional

METRICS = [
    "total_time_s",
    "cpu_user_s",
    "cpu_sys_s",
    "vmrss_before_kb",
    "vmrss_after_kb",
    "throughput_ops_per_s",
    "avg_latency_ns",
    "median_latency_ns",
    "p95_latency_ns",
    "p99_latency_ns",
    "max_latency_ns",
]

def to_float(s: str) -> Optional[float]:
    if s is None:
        return None
    s = s.strip()
    if s == "":
        return None
    try:
        return float(s)
    except Exception:
        return None

def read_csv(path: str) -> List[Dict[str,str]]:
    rows = []
    with open(path, "r", encoding="utf-8") as f:
        reader = csv.DictReader(f)
        for r in reader:
            rows.append(r)
    return rows

def extract_metric_lists(rows: List[Dict[str,str]]) -> Tuple[Dict[str, List[float]], int, int]:
    data = {m: [] for m in METRICS}
    total = len(rows)
    parse_failures = 0
    for r in rows:
        # detect parse failure in total_time_s
        tts = r.get("total_time_s", "")
        if isinstance(tts, str) and tts.upper().startswith("PARSE_ERROR"):
            parse_failures += 1
            continue
        for m in METRICS:
            v = to_float(r.get(m, ""))
            if v is not None:
                data[m].append(v)
    return data, total, parse_failures

def summarize_list(xs: List[float]) -> Dict[str,float]:
    if not xs:
        return {"count": 0, "mean": float("nan"), "min": float("nan"), "max": float("nan"), "std": float("nan")}
    return {
        "count": len(xs),
        "mean": statistics.mean(xs),
        "min": min(xs),
        "max": max(xs),
        "std": statistics.pstdev(xs) if len(xs) > 1 else 0.0,
    }

def perm_test(x: List[float], y: List[float], iterations: int = 2000, seed: int = 12345) -> Optional[float]:
    if not x or not y:
        return None
    rng = random.Random(seed)
    obs = abs(statistics.mean(y) - statistics.mean(x))
    combined = x + y
    n = len(x)
    count = 0
    for _ in range(iterations):
        rng.shuffle(combined)
        a = combined[:n]
        b = combined[n:]
        if abs(statistics.mean(b) - statistics.mean(a)) >= obs:
            count += 1
    return (count + 1) / (iterations + 1)

def format_pct_change(baseline: float, subset: float) -> Optional[float]:
    try:
        return (subset - baseline) / baseline * 100.0 if baseline != 0 else None
    except Exception:
        return None

def format_num(x: float) -> str:
    if x is None or (isinstance(x, float) and (math.isnan(x))):
        return "N/A"
    if isinstance(x, float):
        return f"{x:.6g}"
    return str(x)

def analyze(baseline_csv: str, subset_csv: str, baseline_fail: str, subset_fail: str) -> str:
    base_rows = read_csv(baseline_csv)
    sub_rows = read_csv(subset_csv)
    base_data, base_total, base_failures = extract_metric_lists(base_rows)
    sub_data, sub_total, sub_failures = extract_metric_lists(sub_rows)

    # override failure counts if failure files exist
    try:
        if os.path.isfile(baseline_fail):
            with open(baseline_fail, "r", encoding="utf-8") as f:
                lines = [l for l in f.read().splitlines() if l.strip()]
            base_failures = len(lines)
    except Exception:
        pass
    try:
        if os.path.isfile(subset_fail):
            with open(subset_fail, "r", encoding="utf-8") as f:
                lines = [l for l in f.read().splitlines() if l.strip()]
            sub_failures = len(lines)
    except Exception:
        pass

    out_lines = []
    out_lines.append("Metric,baseline_count,baseline_mean,baseline_min,baseline_max,subset_count,subset_mean,subset_min,subset_max,rel_change_pct,p_value_perm")
    for m in METRICS:
        b_list = base_data.get(m, [])
        s_list = sub_data.get(m, [])
        b_sum = summarize_list(b_list)
        s_sum = summarize_list(s_list)
        rel = format_pct_change(b_sum["mean"], s_sum["mean"]) if b_sum["count"]>0 and s_sum["count"]>0 and not math.isnan(b_sum["mean"]) else None
        p = perm_test(b_list, s_list, iterations=3000) if b_sum["count"] > 0 and s_sum["count"] > 0 else None
        out_lines.append(",".join([
            m,
            str(b_sum["count"]),
            format_num(b_sum["mean"]),
            format_num(b_sum["min"]),
            format_num(b_sum["max"]),
            str(s_sum["count"]),
            format_num(s_sum["mean"]),
            format_num(s_sum["min"]),
            format_num(s_sum["max"]),
            (f"{rel:.4f}" if rel is not None else "N/A") + "%" if rel is not None else "N/A",
            format_num(p)
        ]))

    # error rates
    base_error_rate = base_failures / base_total if base_total>0 else float("nan")
    sub_error_rate = sub_failures / sub_total if sub_total>0 else float("nan")
    out_lines.append("")
    out_lines.append(f"parse_failures_baseline,{base_failures},{base_total},{base_error_rate:.4f}")
    out_lines.append(f"parse_failures_subset,{sub_failures},{sub_total},{sub_error_rate:.4f}")

    text = "\n".join(out_lines)
    return text

def main():
    baseline_csv = "bench_results/baseline/summary.csv"
    subset_csv = "bench_results/subset/summary.csv"
    baseline_fail = "bench_results/baseline/summary_parse_failures.txt"
    subset_fail = "bench_results/subset/summary_parse_failures.txt"
    if not os.path.isfile(baseline_csv) or not os.path.isfile(subset_csv):
        print("Required summary CSVs not found.", file=sys.stderr)
        sys.exit(2)
    result = analyze(baseline_csv, subset_csv, baseline_fail, subset_fail)
    out_path = "bench_results/analysis_results.csv"
    with open(out_path, "w", encoding="utf-8") as f:
        f.write(result)
    print(f"WROTE_ANALYSIS:{out_path}")
    print(result)

if __name__ == "__main__":
    main()