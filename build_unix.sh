#!/bin/bash

echo "Building XPlatformSHM..."
echo

# Create build directory if it doesn't exist
mkdir -p linux_build
cd linux_build

echo "Running CMake configuration..."
cmake .. -DCMAKE_BUILD_TYPE=Release

echo
echo "Building project..."
make -j$(nproc)

echo
echo "Build completed!"