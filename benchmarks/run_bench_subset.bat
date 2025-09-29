@echo off
rem scripts/run_bench_subset.bat
rem Run a smaller subset of the full benchmark matrix on Windows

setlocal enabledelayedexpansion

set "OUTDIR=%~1"
if "%OUTDIR%"=="" set "OUTDIR=.\bench_results\subset"
if not exist "%OUTDIR%" mkdir "%OUTDIR%"

rem locate bench binary (MSVC/Release layout)
if exist ".\build\Release\spm_ip_named_alloc_bench_win.exe" (
  set "BENCH=.\build\Release\spm_ip_named_alloc_bench_win.exe"
) else if exist ".\build\benchmarks\Release\spm_ip_named_alloc_bench_win.exe" (
  set "BENCH=.\build\benchmarks\Release\spm_ip_named_alloc_bench_win.exe"
) else if exist ".\build\Release\spm_ip_named_alloc_bench.exe" (
  set "BENCH=.\build\Release\spm_ip_named_alloc_bench.exe"
) else if exist ".\build\benchmarks\Release\spm_ip_named_alloc_bench.exe" (
  set "BENCH=.\build\benchmarks\Release\spm_ip_named_alloc_bench.exe"
) else (
  echo Bench binary not found. Please build the project or set BENCH_BIN.
  exit /b 2
)

echo Using bench: %BENCH%
echo Results dir: %OUTDIR%
echo.

rem Subset parameters
set "SIZES=16 1024 16384"
set "THREADS=1 8"
set "SCENARIOS=alloc_only alloc_free repeat_same repeat_diff"
set "STRATEGIES=numeric fixed"
if defined TOTAL_OVERRIDE (
  set "TOTAL=%TOTAL_OVERRIDE%"
) else (
  set "TOTAL=1000000"
)
if defined REPEAT_OVERRIDE (
  set "REPEAT=%REPEAT_OVERRIDE%"
) else (
  set "REPEAT=3"
)
set "SHM_NAME=bench_spm_ip_shm"
set "SHM_SIZE=268435456"

set IDX=0
for %%S in (%SIZES%) do (
  for %%N in (%THREADS%) do (
    for %%C in (%SCENARIOS%) do (
      for %%Y in (%STRATEGIES%) do (
        for /L %%R in (1,1,%REPEAT%) do (
          set /a IDX+=1
          for /f "usebackq delims=" %%X in (`powershell -NoProfile -Command "Get-Date -Format 'yyyyMMddTHHmmss'"`) do set "RUN_TS=%%X"
          set "OUTBASE=%OUTDIR%\bench_!RUN_TS!_t%%N_s%%S_%%C_%%Y_r%%R"
          set "JSON_OUT=!OUTBASE!.json"
          set "CSV_OUT=!OUTBASE!.csv"
          set "STDOUT=!OUTBASE!.stdout"
          set "STDERR=!OUTBASE!.stderr"

          echo Running subset: threads=%%N size=%%S scenario=%%C strategy=%%Y repeat=%%R (out=!JSON_OUT!)

          "%BENCH%" --shm-name "%SHM_NAME%" --shm-size "%SHM_SIZE%" --total "%TOTAL%" --threads "%%N" --size "%%S" --scenario "%%C" --name-strategy "%%Y" --name-prefix "benchobj" --out "!JSON_OUT!" --csv --repeat 1 > "!STDOUT!" 2> "!STDERR!"
          if errorlevel 1 (
            echo Run failed; see "!STDERR!"
          )

          (
            echo bench_binary=%BENCH%
            echo threads=%%N
            echo size=%%S
            echo scenario=%%C
            echo strategy=%%Y
            echo total=%TOTAL%
            echo shm_size=%SHM_SIZE%
            echo timestamp=!RUN_TS!
          ) > "!OUTBASE!.meta"

          echo Finished -> !JSON_OUT!
          echo.
        )
      )
    )
  )
)

echo Subset runs completed. Results in %OUTDIR%
endlocal