@echo off
echo Building XPlatformSHM...
echo.

if not exist "build" mkdir build
cd build

echo Running CMake configuration...
cmake .. -G "Visual Studio 16 2019" -A x64

echo.
echo Building project...
cmake --build . --config Release
@cmake --build . --config Debug

echo.
echo Build completed!
echo.
pause