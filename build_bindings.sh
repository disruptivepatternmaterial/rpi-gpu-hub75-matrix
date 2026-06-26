#!/bin/bash
# Build script for rpi-gpu-hub75-matrix Python bindings.
# Run from the repo root directory on a Raspberry Pi with the library installed.

set -e

echo "Building Matrix Bindings"
echo "========================"

# Verify required source files exist.
REQUIRED_FILES=("matrix_bindings.cpp" "matrix_wrapper.c" "matrix_wrapper.h" "librpihub75_gpu.so")
for file in "${REQUIRED_FILES[@]}"; do
    if [ ! -f "$file" ]; then
        echo "ERROR: Required file not found: $file"
        echo "       Run this script from the directory containing the binding files."
        exit 1
    fi
done
echo "OK: All required files found"

# Python version check.
PYTHON_VERSION=$(python3 --version 2>&1 | cut -d' ' -f2)
echo "OK: Python $PYTHON_VERSION"

# Ensure pybind11 is available (prefer system package over pip to avoid PEP 668 errors).
if ! python3 -c "import pybind11" 2>/dev/null; then
    echo "INFO: pybind11 not found."
    echo "      Install via:  sudo apt install python3-pybind11"
    echo "      Or in a venv: pip install pybind11"
    exit 1
fi
echo "OK: pybind11 available"

# Collect include flags into an array to safely handle paths with spaces.
INCLUDE_FLAGS=()
while IFS= read -r flag; do
    INCLUDE_FLAGS+=("$flag")
done < <(python3 -m pybind11 --includes | tr ' ' '\n' | grep -v '^$')

PYTHON_SUFFIX=$(python3-config --extension-suffix)
echo "OK: Extension suffix: $PYTHON_SUFFIX"

# Step 1: Compile the C wrapper with gcc (keeps symbol names unmangled).
echo "Compiling matrix_wrapper.c with gcc..."
gcc -O3 -Wall -fPIC -std=c11 -c matrix_wrapper.c -o matrix_wrapper.o \
    -I. \
    -Wno-unused-result

# Step 2: Compile and link the pybind11 module with g++.
echo "Compiling and linking matrix_bindings.cpp with g++..."
g++ -O3 -Wall -shared -std=c++17 -fPIC \
    "${INCLUDE_FLAGS[@]}" \
    -I. \
    matrix_bindings.cpp matrix_wrapper.o \
    -L. -lrpihub75_gpu \
    -o "matrix_bindings${PYTHON_SUFFIX}"

echo "OK: Bindings built -> matrix_bindings${PYTHON_SUFFIX}"

# Quick import smoke-test.
echo "Testing import..."
if python3 -c "import matrix_bindings; print('OK: Import successful')" 2>/dev/null; then
    echo "OK: Bindings import passed"
else
    echo "WARNING: Import test failed. If librpihub75_gpu.so is not on the library path, run:"
    echo "         sudo cp librpihub75_gpu.so /usr/local/lib/"
    echo "         sudo ldconfig"
fi

echo ""
echo "Build complete. Test with: python3 test_bindings.py"
