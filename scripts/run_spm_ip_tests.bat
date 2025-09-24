@echo off
setlocal enabledelayedexpansion
REM CI-friendly test runner: uses 'build' directory and non-interactive short waits

echo ====================================================
echo Running spm_ip examples automated tests
echo ====================================================
echo.

rem Ensure build output dir exists (use 'build' for consistency)
if not exist build mkdir build

rem Configure CMake build directory (create cache)
cmake -S . -B build
if errorlevel 1 (
  echo CMake configure failed
  exit /b 1
)

rem Build project (Debug)
cmake --build build --config Debug --parallel 4
if errorlevel 1 (
  echo Build failed
  exit /b 1
)

rem (directory creation moved above)

rem ---------- Producer/Consumer basic test ----------
echo Starting producer -> consumer test (text messages)
start "" /B build\Debug\spm_ip_producer.exe --count 5 --interval 200 > build\spm_ip_producer.log 2>&1
REM Short sleep to allow producer to start - CI-friendly
timeout /t 1 >nul
build\Debug\spm_ip_consumer.exe --count 5 --interval 100 > build\spm_ip_consumer.log 2>&1

echo.
echo ----- spm_ip_producer.log -----
type build\spm_ip_producer.log
echo.
echo ----- spm_ip_consumer.log -----
type build\spm_ip_consumer.log
echo.

rem ---------- Complex data test ----------
echo Starting complex data producer -> consumer test
start "" /B build\Debug\spm_ip_complex_data.exe --producer --count 3 --interval 200 > build\spm_ip_complex_producer.log 2>&1
REM Short sleep to allow producer to start - CI-friendly
timeout /t 1 >nul
build\Debug\spm_ip_complex_data.exe --consumer --count 3 --interval 100 > build\spm_ip_complex_consumer.log 2>&1

echo.
echo ----- spm_ip_complex_producer.log -----
type build\spm_ip_complex_producer.log
echo.
echo ----- spm_ip_complex_consumer.log -----
type build\spm_ip_complex_consumer.log
echo.

echo Tests completed.
endlocal
exit /b 0