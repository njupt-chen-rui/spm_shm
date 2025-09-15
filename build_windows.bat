@echo off
echo Building XPlatformSHM...
echo.

if not exist "win_build" mkdir win_build
cd win_build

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
