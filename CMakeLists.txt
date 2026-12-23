cmake_minimum_required(VERSION 3.20)

project(OpenSafetyRTOS
    VERSION 0.1.0
    DESCRIPTION "Safety-Critical Real-Time Operating System (ASIL-D)"
    LANGUAGES C ASM
)

# ---------------------------------------------------------------------------
# Global build options
# ---------------------------------------------------------------------------
option(SAFETY_ASIL_D
    "Enable ASIL-D safety partition compiler flags and definitions"
    ON
)

set(TARGET_ARCH "arm-cortex-m" CACHE STRING
    "Target architecture: arm-cortex-m | riscv"
)
set_property(CACHE TARGET_ARCH PROPERTY STRINGS "arm-cortex-m" "riscv")

# ---------------------------------------------------------------------------
# Toolchain guard: warn if not cross-compiling
# ---------------------------------------------------------------------------
if(NOT CMAKE_CROSSCOMPILING)
    message(WARNING
        "CMAKE_CROSSCOMPILING is not set. "
        "Did you forget to pass -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-arm-cortex-m4.cmake ?"
    )
endif()

# ---------------------------------------------------------------------------
# Global compiler standards
# ---------------------------------------------------------------------------
# C99 project-wide: matches MISRA C:2012 (which targets C99) and the coding
# standards in CONTRIBUTING.md.
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)   # -std=c99, not -std=gnu99

# ---------------------------------------------------------------------------
# Global compile definitions
# ---------------------------------------------------------------------------
if(SAFETY_ASIL_D)
    add_compile_definitions(SAFETY_ASIL_D=1)
    message(STATUS "ASIL-D safety partition: ENABLED")
else()
    message(STATUS "ASIL-D safety partition: DISABLED")
endif()

add_compile_definitions(
    OPENSAFETY_RTOS_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    OPENSAFETY_RTOS_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    OPENSAFETY_RTOS_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)

# ---------------------------------------------------------------------------
# Subdirectories
# ---------------------------------------------------------------------------
option(OPENSAFETY_QA "Treat first-party compiler warnings as errors" OFF)
if(OPENSAFETY_QA AND TARGET_ARCH STREQUAL "arm-cortex-m")
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
    add_compile_options(-g1)
endif()
add_subdirectory(kernel)
add_subdirectory(arch)
add_subdirectory(hal)

if(OPENSAFETY_QA)
    foreach(target IN ITEMS opensafety_safety_function opensafety_arch_arm_cortex_m)
        if(TARGET ${target})
            target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Werror>")
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------
# Testing (CTest)
#
# NOTE: unit tests are a STANDALONE host-compiled project (tests/unit has
# its own project()) and are NOT part of this — potentially cross-compiled —
# build tree. Run them with:
#     cmake -S tests/unit -B build-host
#     cmake --build build-host
#     ctest --test-dir build-host --output-on-failure
# Only integration tests (target/QEMU/HIL) hang off this build tree.
# ---------------------------------------------------------------------------
include(CTest)
option(OPENSAFETY_QEMU_SMOKE "Build the Cortex-M4 FreeRTOS boot test for QEMU" OFF)

if(OPENSAFETY_QEMU_SMOKE AND NOT BUILD_TESTING)
    message(FATAL_ERROR "OPENSAFETY_QEMU_SMOKE requires BUILD_TESTING=ON.")
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------
message(STATUS "")
message(STATUS "=== OpenSafetyRTOS v${PROJECT_VERSION} ===")
message(STATUS "  TARGET_ARCH   : ${TARGET_ARCH}")
message(STATUS "  SAFETY_ASIL_D : ${SAFETY_ASIL_D}")
message(STATUS "  BUILD_TESTING : ${BUILD_TESTING}")
message(STATUS "  Toolchain     : ${CMAKE_TOOLCHAIN_FILE}")
message(STATUS "")
