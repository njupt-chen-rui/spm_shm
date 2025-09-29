#!/usr/bin/env python3
"""
Cross-platform benchmark runner
Usage: python benchmarks/run_bench.py [--outdir OUTDIR] [--mode full|subset|auto] [--bench-bin PATH] [--total N] [--repeat N] [--strace]
This script unifies the behavior of run_bench.sh and run_bench.bat into a single Python launcher.
"""
import argparse
import os
import platform
import shutil
import subprocess
import sys
from datetime import datetime

def timestamp():
    return datetime.now().strftime("%Y%m%dT%H%M%S")

def find_bench_bin(cli_bin):
    env_bin = os.environ.get("BENCH_BIN")
    if cli_bin:
        if os.path.exists(cli_bin):
            return cli_bin
    if env_bin and os.path.exists(env_bin):
        return env_bin
    candidates = [
        os.path.join(".", "benchmarks", "spm_ip_named_alloc_bench.exe"),
        os.path.join(".", "benchmarks", "spm_ip_named_alloc_bench"),
        os.path.join(".", "build", "benchmarks", "spm_ip_named_alloc_bench.exe"),
        os.path.join(".", "build", "benchmarks", "spm_ip_named_alloc_bench"),
        os.path.join(".", "build", "Release", "spm_ip_named_alloc_bench.exe"),
        os.path.join(".", "build", "benchmarks", "Release", "spm_ip_named_alloc_bench.exe"),
        os.path.join(".", "win_build", "benchmarks", "spm_ip_named_alloc_bench.exe"),
    ]
    for p in candidates:
        if os.path.exists(p) and os.access(p, os.X_OK):
            return p
    return None

def extract_json_from_text(text):
    first = text.find('{')
    last = text.rfind('}')
    if first == -1 or last == -1 or last < first:
        return None
    return text[first:last+1]

def run_bench_once(bench, outbase, args_list, use_strace):
    json_out = outbase + ".json"
    stdout_out = outbase + ".stdout"
    stderr_out = outbase + ".stderr"
    strace_out = outbase + ".strace"

    # If strace requested and present, run under strace on Unix-like systems
    if use_strace and platform.system() != "Windows" and shutil.which("strace"):
        cmd = ["strace", "-ff", "-c", "-o", strace_out, bench] + args_list
        try:
            subprocess.run(cmd)
        except Exception as e:
            print(f"Failed to run strace: {e}", file=sys.stderr)
            return False
        # Note: strace writes per-process files like strace_out.PID
    else:
        try:
            proc = subprocess.run([bench] + args_list, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        except FileNotFoundError as e:
            print(f"Benchmark binary not found when executing: {e}", file=sys.stderr)
            return False
        except Exception as e:
            print(f"Exception while running benchmark: {e}", file=sys.stderr)
            return False

        # save stdout/stderr
        try:
            with open(stdout_out, "w", encoding="utf-8") as f:
                f.write(proc.stdout)
            with open(stderr_out, "w", encoding="utf-8") as f:
                f.write(proc.stderr)
        except Exception:
            pass

        if proc.returncode != 0:
            print(f"Benchmark run failed; see {stderr_out}", file=sys.stderr)

    # If JSON not present, try to extract JSON from stdout file
    if not os.path.exists(json_out) and os.path.exists(stdout_out):
        try:
            text = open(stdout_out, "r", encoding="utf-8").read()
            jtext = extract_json_from_text(text)
            if jtext:
                with open(json_out, "w", encoding="utf-8") as f:
                    f.write(jtext)
        except Exception:
            pass

    return True

def write_meta(outbase, bench, threads, size, scenario, strategy, total, shm_size, ts):
    meta_path = outbase + ".meta"
    try:
        with open(meta_path, "w", encoding="utf-8") as f:
            f.write(f"bench_binary={bench}\n")
            f.write(f"threads={threads}\n")
            f.write(f"size={size}\n")
            f.write(f"scenario={scenario}\n")
            f.write(f"strategy={strategy}\n")
            f.write(f"total={total}\n")
            f.write(f"shm_size={shm_size}\n")
            f.write(f"timestamp={ts}\n")
    except Exception:
        pass

def main():
    parser = argparse.ArgumentParser(description="Cross-platform benchmark runner")
    parser.add_argument("--outdir", "-o", default="./bench_results")
    parser.add_argument("--mode", choices=("full","subset","auto"), default="auto")
    parser.add_argument("--bench-bin", default="")
    parser.add_argument("--total", type=int, default=1000000)
    parser.add_argument("--repeat", type=int, default=None)
    parser.add_argument("--strace", action="store_true", help="Run under strace on Unix-like systems")
    args = parser.parse_args()

    outdir = args.outdir
    mode = args.mode
    bench_bin = args.bench_bin

    # auto-detect mode
    if mode == "auto":
        if os.path.exists("./bench_results_subset"):
            mode = "subset"
        else:
            mode = "full"

    os.makedirs(outdir, exist_ok=True)

    bench = find_bench_bin(bench_bin)
    if not bench:
        print("Bench binary not found. Build project or set BENCH_BIN or --bench-bin", file=sys.stderr)
        sys.exit(2)

    print(f"Using bench binary: {bench}")
    print(f"Results directory: {outdir}")
    print(f"Mode: {mode}")
    print("")

    if mode == "subset":
        SIZES = [16,1024,16384]
        THREADS = [1,8,32]
        REPEAT = args.repeat if args.repeat is not None else 3
        TOTAL = args.total
    else:
        SIZES = [16,64,256,1024,16384]
        THREADS = [1,2,4,8,16,32]
        REPEAT = args.repeat if args.repeat is not None else 1
        TOTAL = args.total

    SCENARIOS = ["alloc_only","alloc_free","repeat_same","repeat_diff"]
    STRATEGIES = ["numeric","fixed"]
    SHM_NAME = "bench_spm_ip_shm"
    SHM_SIZE = 256 * 1024 * 1024

    idx = 0
    for size in SIZES:
        for threads in THREADS:
            for scenario in SCENARIOS:
                for strategy in STRATEGIES:
                    for r in range(1, REPEAT+1):
                        idx += 1
                        ts = timestamp()
                        outbase = os.path.join(outdir, f"bench_{ts}_t{threads}_s{size}_{scenario}_{strategy}_r{r}")
                        json_out = outbase + ".json"
                        print(f"Running: threads={threads} size={size} scenario={scenario} strategy={strategy} (out={json_out})")

                        args_list = [
                            "--shm-name", str(SHM_NAME),
                            "--shm-size", str(SHM_SIZE),
                            "--total", str(TOTAL),
                            "--threads", str(threads),
                            "--size", str(size),
                            "--scenario", str(scenario),
                            "--name-strategy", str(strategy),
                            "--name-prefix", "benchobj",
                            "--out", json_out,
                            "--csv",
                            "--repeat", "1"
                        ]

                        ok = run_bench_once(bench, outbase, args_list, args.strace)

                        write_meta(outbase, bench, threads, size, scenario, strategy, TOTAL, SHM_SIZE, ts)
                        print(f"Finished run -> {json_out}")
                        print()

    print(f"All runs completed. Results in {outdir}")

if __name__ == "__main__":
    main()