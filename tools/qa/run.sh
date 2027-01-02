#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."

python3 tools/qa/test_evidence.py
python3 tools/qa/watchdog_review.py
cmake -S tests/unit -B build-host -DOPENSAFETY_QA=ON
cmake --build build-host --parallel
ctest --test-dir build-host --output-on-failure --no-tests=error

cmake -S . -B build-qemu -DOPENSAFETY_QA=ON -DTARGET_ARCH=arm-cortex-m \
    -DSAFETY_ASIL_D=ON -DOPENSAFETY_QEMU_SMOKE=ON -DBUILD_TESTING=ON \
    -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-arm-cortex-m4.cmake
cmake --build build-qemu --parallel
ctest --test-dir build-qemu --output-on-failure --no-tests=error
python3 tools/qa/traceability.py --host build-host --arm build-qemu
python3 tools/qa/arm_coverage.py
python3 tools/qa/arm_instructions.py
# Use the same Arm GCC installation and matching gcov tools as CMake.
compiler=$(sed -n 's/^CMAKE_C_COMPILER:[^=]*=//p' build-qemu/CMakeCache.txt)
PATH="$(dirname "$compiler"):$PATH" python3 tools/qa/arm_conditions.py
PATH="$(dirname "$compiler"):$PATH" python3 tools/qa/arm_conditions.py --freertos
python3 tools/qa/check.py "$@"
