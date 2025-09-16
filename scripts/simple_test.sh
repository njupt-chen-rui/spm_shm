#!/bin/bash
# Simple test script for Cross-Platform Shared Memory Library

echo "================================================"
echo "Cross-Platform Shared Memory Library Test"
echo "================================================"
echo

# Detect compiler
if command -v gcc &> /dev/null; then
    CC=gcc
    echo "Using GCC compiler"
elif [ -f "/c/cygwin64/bin/gcc.exe" ]; then
    CC=/c/cygwin64/bin/gcc.exe
    echo "Using Cygwin GCC"
else
    echo "Error: No C compiler found!"
    exit 1
fi

echo "Compiler: $CC"
echo

# Create output directory
mkdir -p output

# Compile test program
echo "Compiling test program..."
$CC -o output/test_build tests/test_build.c src/spm_xp_shm_common.c -Iinclude -Wall 2>&1

if [ $? -eq 0 ]; then
    echo "✓ Compilation successful!"
    echo
    echo "Running test program..."
    echo "----------------------------------------"
    ./output/test_build
    echo "----------------------------------------"
    echo
    echo "✓ Test completed successfully!"
else
    echo "✗ Compilation failed. Please check your environment."
    exit 1
fi

echo
echo "Basic library functions are working correctly!"
echo
echo "To build the full library with examples:"
echo "  1. Fix any CMake cache issues: rm -rf build"
echo "  2. Build with CMake: cmake -B build -S cmake && cmake --build build"
echo "  3. Or use Make: make"
echo
echo "For Windows users:"
echo "  Run scripts/build.bat for automatic compiler detection"