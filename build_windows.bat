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

rem Try several common generators (more robust across VS versions / Ninja)
echo Trying CMake generator "Visual Studio 17 2022"...
cmake .. -G "Visual Studio 17 2022" -A x64
if %ERRORLEVEL% EQU 0 goto :cmake_config_done_with_gen

echo Trying CMake generator "Visual Studio 16 2019"...
cmake .. -G "Visual Studio 16 2019" -A x64
if %ERRORLEVEL% EQU 0 goto :cmake_config_done_with_gen

echo Trying CMake generator "Visual Studio 15 2017"...
cmake .. -G "Visual Studio 15 2017" -A x64
if %ERRORLEVEL% EQU 0 goto :cmake_config_done_with_gen

echo Trying CMake generator "Ninja"...
cmake .. -G "Ninja"
if %ERRORLEVEL% EQU 0 goto :cmake_config_done_with_gen

rem Fallback to default CMake generator (let CMake choose)
echo.
echo All specific generator attempts failed. Trying default CMake generator...
cmake ..
if %ERRORLEVEL% NEQ 0 (
    echo ERROR: CMake configuration failed.
    popd
    exit /b 1
)

goto :cmake_config_done

:cmake_config_done_with_gen
echo CMake configuration succeeded with chosen generator.
:cmake_config_done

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
