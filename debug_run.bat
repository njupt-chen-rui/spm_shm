@echo off

set "BENCH=.\win_build\Debug\spm_ip_named_alloc_bench.exe"
set "SIZES=16"
set "THREADS=8"
set "SCENARIOS=alloc_free"
set "STRATEGIES=numeric"
set "TOTAL=10000"
set "REPEAT=3"

set "SHM_NAME=bench_spm_ip_shm"
set "SHM_SIZE=268435456"

set IDX=0

"%BENCH%" --shm-name "%SHM_NAME%" --shm-size "%SHM_SIZE%" --total "%TOTAL%" --threads "%THREADS%" --size "%SIZES%" --scenario "%SCENARIOS%" --name-strategy "%STRATEGIES%" --name-prefix "benchobj" 
@REM --out "!JSON_OUT!" --csv --repeat 1 > "!STDOUT!" 2> "!STDERR!"
