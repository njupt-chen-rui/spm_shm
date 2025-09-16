#!/bin/bash

set -e  # Exit on any error

echo "Testing XP Memory Manager..."
echo

# Function to cleanup shared memory segments
cleanup_shm() {
    echo "Cleaning up shared memory segments..."
    # Clean up any existing shared memory segments that might be left over
    for shm in /dev/shm/test_shm_* /dev/shm/example_memory_rw* /dev/shm/*_mgr_mutex*; do
        if [ -e "$shm" ]; then
            echo "  Removing: $shm"
            rm -f "$shm" 2>/dev/null || true
        fi
    done
    
    # Also clean up POSIX named semaphores and mutexes
    for sem in /dev/shm/sem.*test_shm* /dev/shm/sem.*example_memory_rw* /dev/shm/sem.*mgr_mutex*; do
        if [ -e "$sem" ]; then
            echo "  Removing semaphore: $sem"
            rm -f "$sem" 2>/dev/null || true
        fi
    done
}

# Cleanup function to be called on script exit
trap cleanup_shm EXIT

# Initial cleanup
cleanup_shm

# Create build directory if it doesn't exist
mkdir -p linux_build
cd linux_build

echo "Running CMake configuration..."
cmake .. -DCMAKE_BUILD_TYPE=Release

echo
echo "Building project..."
make -j$(nproc)

echo
echo "Running memory manager unit tests..."
if ./spm_xp_test_memory; then
    echo "✓ Unit tests passed successfully"
else
    echo "✗ Unit tests failed"
    exit 1
fi

echo
echo "Cleaning up shared memory before examples..."
cleanup_shm

echo
echo "Running memory read/write example..."
echo "Writing 5 test entries..."
if ./example_memory_rw -w 5; then
    echo "✓ Write test completed successfully"
else
    echo "✗ Write test failed"
    exit 1
fi

echo
echo "Listing all entries..."
if ./example_memory_rw -l; then
    echo "✓ List test completed successfully"
else
    echo "✗ List test failed"
    exit 1
fi

echo
echo "Reading specific entry..."
if ./example_memory_rw -r 1; then
    echo "✓ Read test completed successfully"
else
    echo "✗ Read test failed"
    exit 1
fi

echo
echo "All tests completed successfully!"