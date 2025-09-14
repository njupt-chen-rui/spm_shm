@echo off
REM Build script for Cross-Platform Shared Memory Library
REM This script attempts to find and use an available C compiler

echo ============================================
echo Cross-Platform Shared Memory Build Script
echo ============================================
echo.

REM Try to detect available compilers
set COMPILER_FOUND=0

REM Check for MinGW gcc
where gcc >nul 2>&1
if %ERRORLEVEL% EQU 0 (
    echo Found: gcc (MinGW or system GCC)
    set COMPILER=gcc
    set COMPILER_FOUND=1
    goto :BUILD
)

REM Check for MSVC cl
where cl >nul 2>&1
if %ERRORLEVEL% EQU 0 (
    echo Found: cl (Microsoft Visual C++)
    set COMPILER=cl
    set COMPILER_FOUND=1
    goto :BUILD
)

REM Check for Cygwin gcc
if exist "C:\cygwin64\bin\gcc.exe" (
    echo Found: Cygwin gcc
    echo Note: Run from Cygwin terminal for best results
    set COMPILER=C:\cygwin64\bin\gcc.exe
    set COMPILER_FOUND=1
    goto :BUILD
)

REM Check for Cygwin gcc (32-bit)
if exist "C:\cygwin\bin\gcc.exe" (
    echo Found: Cygwin gcc (32-bit)
    echo Note: Run from Cygwin terminal for best results
    set COMPILER=C:\cygwin\bin\gcc.exe
    set COMPILER_FOUND=1
    goto :BUILD
)

REM No compiler found
if %COMPILER_FOUND% EQU 0 (
    echo ERROR: No C compiler found!
    echo.
    echo Please install one of the following:
    echo   - MinGW-w64: https://www.mingw-w64.org/
    echo   - Visual Studio: https://visualstudio.microsoft.com/
    echo   - Cygwin with gcc: https://www.cygwin.com/
    echo.
    echo Or use CMake to build the project:
    echo   cmake -B build
    echo   cmake --build build
    echo.
    pause
    exit /b 1
)

:BUILD
echo.
echo Using compiler: %COMPILER%
echo.

REM Create build directory
if not exist "build" mkdir build

REM Build based on compiler type
if "%COMPILER%"=="cl" (
    echo Building with MSVC...
    cl /Iinclude /Fe:build\test_build.exe tests\test_build.c src\spm_xp_shm_common.c /link /SUBSYSTEM:CONSOLE
    if %ERRORLEVEL% NEQ 0 (
        echo Build failed!
        pause
        exit /b 1
    )
) else (
    echo Building with GCC...
    %COMPILER% -o build/test_build.exe tests/test_build.c src/spm_xp_shm_common.c -Iinclude -Wall -Wextra
    if %ERRORLEVEL% NEQ 0 (
        echo Build failed!
        pause
        exit /b 1
    )
)

echo.
echo Build successful!
echo.
echo Running test program...
echo ========================================
build\test_build.exe
echo ========================================
echo.
echo To build the full library with examples:
echo   - Use CMake: cmake -B build -S cmake && cmake --build build
echo   - Or use Make: make
echo.
pause