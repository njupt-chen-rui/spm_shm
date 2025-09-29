#!/usr/bin/env bash
# Cross-platform shim -> benchmarks/run_bench.py
# This script forwards arguments to the unified Python runner.
set -euo pipefail

# Resolve script dir and target python script path
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PYTHON_PROG=""
if command -v python3 >/dev/null 2>&1; then
  PYTHON_PROG=python3
elif command -v python >/dev/null 2>&1; then
  PYTHON_PROG=python
fi

if [ -z "${PYTHON_PROG}" ]; then
  echo "Python 3 not found. Please install Python 3 or run ${SCRIPT_DIR}/run_bench.py with your interpreter."
  exit 2
fi

exec "${PYTHON_PROG}" "${SCRIPT_DIR}/run_bench.py" "$@"