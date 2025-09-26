@echo off
echo Building XPlatformSHM...
echo.

rem Ensure cmake is available
where cmake > nul 2>&1
if %ERRORLEVEL% NEQ 0 (
    echo ERROR: cmake not found in PATH.
    echo Please install CMake and ensure it's on PATH.
    exit /b 1
)

rem Create and switch to build directory (use pushd/popd for safety)
if not exist "win_build" mkdir win_build
pushd win_build

echo Running CMake configuration...

rem First try the recommended Visual Studio generator (if VS is installed)
cmake .. -G "Visual Studio 16 2019" -A x64
if %ERRORLEVEL% NEQ 0 (
    echo.
    echo Visual Studio generator configuration failed or is unavailable.
    echo Trying default CMake generator...
    cmake ..
    if %ERRORLEVEL% NEQ 0 (
        echo ERROR: CMake configuration failed.
        popd
        exit /b 1
    )
)

echo.
echo Building project (Debug)...
cmake --build . --config Debug
if %ERRORLEVEL% NEQ 0 (
    echo Debug build failed. Attempting Release build...
    cmake --build . --config Release
    if %ERRORLEVEL% NEQ 0 (
        echo ERROR: Both Release and Debug builds failed.
        popd
        exit /b 1
    )
)

popd

echo.
echo Build completed!
echo.
REM Non-interactive (CI-friendly) - no pause
