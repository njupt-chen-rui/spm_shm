@echo off
echo Testing XP Memory Manager...
echo.

if not exist "build" mkdir build
cd build

echo Running CMake configuration...
cmake .. -G "Visual Studio 16 2019" -A x64

echo.
echo Building project...
cmake --build . --config Release

echo.
echo Running memory manager unit tests...
Release\spm_xp_test_memory.exe

echo.
echo Running memory read/write example...
echo Writing 5 test entries...
Release\example_memory_rw.exe -w 5

echo.
echo Listing all entries...
Release\example_memory_rw.exe -l

echo.
echo Reading specific entry...
Release\example_memory_rw.exe -r 1

echo.
echo Test completed!
echo.
pause