@echo off
rem Cross-platform shim -> benchmarks\run_bench.py
rem Usage: run this batch file or call the Python script directly
setlocal enabledelayedexpansion

rem Resolve directory of this script (ends with backslash)
set "SCRIPT_DIR=%~dp0"

rem Ensure the Python runner exists
if exist "%SCRIPT_DIR%run_bench.py" (
  rem Prefer python3, fall back to python
  where python3 >nul 2>&1
  if %ERRORLEVEL% EQU 0 (
    set "PY=python3"
  ) else (
    where python >nul 2>&1
    if %ERRORLEVEL% EQU 0 (
      set "PY=python"
    ) else (
      echo Python 3 not found. Please install Python 3 or run "%SCRIPT_DIR%run_bench.py" with your interpreter.
      exit /b 2
    )
  )

  "%PY%" "%SCRIPT_DIR%run_bench.py" %*
) else (
  echo Could not find "%SCRIPT_DIR%run_bench.py"
  exit /b 3
)

endlocal