@echo off
echo Testing XP Memory Manager...
echo.

rem Use consistent build directory name
if not exist "win_build" mkdir win_build
pushd win_build

echo Running CMake configuration...
cmake .. -G "Visual Studio 16 2019" -A x64
if %ERRORLEVEL% NEQ 0 (
    echo ERROR: CMake configuration failed!
    popd
    pause
    exit /b 1
)

echo.
echo Building project...
cmake --build . --config Release
if %ERRORLEVEL% NEQ 0 (
    echo ERROR: Build failed!
    popd
    pause
    exit /b 1
)

echo.
echo Running memory manager unit tests...
Release\spm_xp_test_memory.exe
if %ERRORLEVEL% NEQ 0 (
    echo ERROR: Memory manager tests failed!
    popd
    pause
    exit /b 1
)

echo.
echo Running memory read/write example...
echo Writing 5 test entries...
rem Use the older example_memory_rw.exe for better compatibility
if exist "Release\example_memory_rw.exe" (
    echo Using example_memory_rw.exe
    Release\example_memory_rw.exe -w 5
    if %ERRORLEVEL% NEQ 0 (
        echo ERROR: Write operation failed!
        popd
        pause
        exit /b 1
    )

    echo.
    echo Listing all entries...
    Release\example_memory_rw.exe -l
    if %ERRORLEVEL% NEQ 0 (
        echo ERROR: List operation failed!
        popd
        pause
        exit /b 1
    )

    echo.
    echo Reading specific entry...
    Release\example_memory_rw.exe -r 1
    if %ERRORLEVEL% NEQ 0 (
        echo ERROR: Read operation failed!
        popd
        pause
        exit /b 1
    )
) else if exist "Release\spm_ip_memory_rw.exe" (
    echo Using spm_ip_memory_rw.exe
    rem For spm_ip_memory_rw.exe, we need to run all operations in a single command
    rem to keep the shared memory connection alive
    echo Writing 5 test entries...
    Release\spm_ip_memory_rw.exe -w 5
    if %ERRORLEVEL% NEQ 0 (
        echo ERROR: Write operation failed!
        popd
        pause
        exit /b 1
    )

    echo.
    echo Listing all entries...
    Release\spm_ip_memory_rw.exe -l
    if %ERRORLEVEL% NEQ 0 (
        echo WARNING: List operation failed, trying with write operation first...
        rem Try again with a write operation to ensure shared memory is created
        Release\spm_ip_memory_rw.exe -w 1
        if %ERRORLEVEL% NEQ 0 (
            echo ERROR: Failed to create shared memory!
            popd
            pause
            exit /b 1
        )
        Release\spm_ip_memory_rw.exe -l
        if %ERRORLEVEL% NEQ 0 (
            echo ERROR: List operation still failed!
            popd
            pause
            exit /b 1
        )
    )

    echo.
    echo Reading specific entry...
    Release\spm_ip_memory_rw.exe -r 1
    if %ERRORLEVEL% NEQ 0 (
        echo WARNING: Read operation failed, trying with write operation first...
        Release\spm_ip_memory_rw.exe -w 1
        if %ERRORLEVEL% NEQ 0 (
            echo ERROR: Failed to create shared memory!
            popd
            pause
            exit /b 1
        )
        Release\spm_ip_memory_rw.exe -r 1
        if %ERRORLEVEL% NEQ 0 (
            echo ERROR: Read operation still failed!
            popd
            pause
            exit /b 1
        )
    )
) else (
    echo ERROR: Neither example_memory_rw.exe nor spm_ip_memory_rw.exe found!
    popd
    pause
    exit /b 1
)

echo.
echo Test completed!
echo.
popd
pause