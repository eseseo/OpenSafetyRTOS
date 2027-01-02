include(FetchContent)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_program(QEMU_SYSTEM_ARM qemu-system-arm REQUIRED)

add_library(freertos_config INTERFACE)
target_include_directories(freertos_config INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
set(FREERTOS_PORT GCC_ARM_CM4_MPU)

# FreeRTOS-Kernel V11.3.1 (MIT).
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(freertos_kernel
    URL https://codeload.github.com/FreeRTOS/FreeRTOS-Kernel/tar.gz/3a22924e0a9ddbbc8b0758881c33b3422a5cc20d
    URL_HASH SHA256=e7d25915c043f4695eb066117cc60a42e7c58e421d971ebaf6fe2ec97208d658
)
FetchContent_MakeAvailable(freertos_kernel)

option(OPENSAFETY_ARM_COVERAGE "Instrument separate QEMU images for gcov masking MC/DC" OFF)
option(OPENSAFETY_FREERTOS_COVERAGE "Collect separate FreeRTOS C coverage" OFF)
if(OPENSAFETY_ARM_COVERAGE AND OPENSAFETY_FREERTOS_COVERAGE)
    message(FATAL_ERROR "Use separate coverage builds")
endif()
if(OPENSAFETY_ARM_COVERAGE OR OPENSAFETY_FREERTOS_COVERAGE)
    if(NOT CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_C_COMPILER_VERSION VERSION_LESS 14)
        message(FATAL_ERROR "Arm GCC 14+ required for -fcondition-coverage")
    endif()
    set(cov_flags -ftest-coverage -fprofile-arcs -fcondition-coverage -fprofile-info-section -fdata-sections)
endif()
if(OPENSAFETY_FREERTOS_COVERAGE)
    target_compile_definitions(freertos_config INTERFACE OSR_VENDOR_TICK=1)
    target_compile_options(freertos_kernel PRIVATE ${cov_flags})
    # Naked handlers and assembly wrappers must not receive compiler counters.
    option(OSR_FAULT_PROFILE "Keep private guards for QEMU operand fault injection" OFF)
    if(OSR_FAULT_PROFILE)
        set_property(SOURCE "${freertos_kernel_SOURCE_DIR}/portable/Common/mpu_wrappers_v2.c"
            TARGET_DIRECTORY freertos_kernel_port APPEND PROPERTY COMPILE_OPTIONS -fno-ipa-vrp -fno-ipa-cp -fno-inline)
    endif()
    target_compile_options(freertos_kernel_port PRIVATE ${cov_flags} -fprofile-filter-files=mpu_wrappers_v2[.]c)
elseif(OPENSAFETY_ARM_COVERAGE)
    foreach(lib opensafety_safety_function opensafety_arch_arm_cortex_m)
        target_compile_options(${lib} PRIVATE ${cov_flags})
    endforeach()
    foreach(hal safety_timer safety_io mpu_monitor)
        set_source_files_properties(${PROJECT_SOURCE_DIR}/hal/mps2/${hal}.c
            PROPERTIES COMPILE_OPTIONS "${cov_flags}")
    endforeach()
endif()

set(linker_script ${CMAKE_CURRENT_SOURCE_DIR}/memory.ld)
function(add_an386_image target)
    add_executable(${target} startup.S boot_post.S boot_test.c ${PROJECT_SOURCE_DIR}/hal/mps2/safety_timer.c
        ${PROJECT_SOURCE_DIR}/hal/mps2/safety_io.c
        ${PROJECT_SOURCE_DIR}/hal/mps2/mpu_monitor.c)
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/hal/mps2)
    if(OPENSAFETY_QA)
        target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Werror>")
    endif()
    set_target_properties(${target} PROPERTIES SUFFIX ".elf" LINK_DEPENDS "${linker_script};${CMAKE_CURRENT_SOURCE_DIR}/image_crc.py")
    target_link_libraries(${target} PRIVATE freertos_kernel opensafety_safety_function)
    if(OPENSAFETY_ARM_COVERAGE OR OPENSAFETY_FREERTOS_COVERAGE)
        target_compile_definitions(${target} PRIVATE OSR_COVERAGE=1)
        target_link_libraries(${target} PRIVATE gcov)
        target_link_options(${target} PRIVATE "LINKER:--defsym,end=__ram_used_end__")
    endif()
    if(OPENSAFETY_FREERTOS_COVERAGE)
        target_link_options(${target} PRIVATE "LINKER:--defsym,__vendor_gcov=1")
    endif()
    target_link_options(${target} PRIVATE -nostartfiles "LINKER:-T,${linker_script}"
        "LINKER:-z,noexecstack")
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/image_crc.py"
            "${CMAKE_OBJCOPY}" $<TARGET_FILE:${target}> VERBATIM)
endfunction()

function(add_an386_test target test_name)
    add_an386_image(${target})
    add_test(NAME ${test_name}
        COMMAND "${QEMU_SYSTEM_ARM}" -machine mps2-an386 -icount shift=3,sleep=off -display none -serial none -monitor none
            -semihosting-config enable=on,target=native -kernel $<TARGET_FILE:${target}>
    )
    set_tests_properties(${test_name} PROPERTIES TIMEOUT 15)
endfunction()

add_an386_test(osr_qemu_cortex_m4 qemu_cortex_m4_boot)
add_an386_test(osr_qemu_ivt_reset qemu_ivt_level3_reset)
target_compile_definitions(osr_qemu_ivt_reset PRIVATE OSR_TEST_IVT_RESET=1)

add_an386_test(osr_qemu_ivt_crc qemu_ivt_crc_reset)
target_compile_definitions(osr_qemu_ivt_crc PRIVATE OSR_TEST_IVT_RESET=1 OSR_TEST_IVT_CRC=1)

add_an386_test(osr_qemu_stall_reset qemu_stall_output_watchdog_reset)
target_compile_definitions(osr_qemu_stall_reset PRIVATE OSR_TEST_STALL_RESET=1)

add_an386_test(osr_qemu_device_fault qemu_qm_timer_access_denied)
target_compile_definitions(osr_qemu_device_fault PRIVATE OSR_TEST_DEVICE_FAULT=1)

add_an386_test(osr_qemu_ram_post qemu_march_control)
target_compile_definitions(osr_qemu_ram_post PRIVATE OSR_TEST_RAM_POST=1)
target_link_options(osr_qemu_ram_post PRIVATE "LINKER:--defsym,__ram_post_test=1")
add_test(NAME qemu_ram_post_rejection COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/post_rejection.py" "${QEMU_SYSTEM_ARM}" "${CMAKE_OBJCOPY}"
    $<TARGET_FILE:osr_qemu_ram_post> SRAM 1)
foreach(phase RANGE 2 5)
    add_test(NAME qemu_ram_post_rejection_${phase} COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/post_rejection.py" "${QEMU_SYSTEM_ARM}" "${CMAKE_OBJCOPY}"
        $<TARGET_FILE:osr_qemu_ram_post> SRAM ${phase})
endforeach()
add_test(NAME qemu_rom_post_rejection COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/post_rejection.py" "${QEMU_SYSTEM_ARM}" "${CMAKE_OBJCOPY}"
    $<TARGET_FILE:osr_qemu_cortex_m4> image)
add_test(NAME qemu_march_rom_post_rejection COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/post_rejection.py" "${QEMU_SYSTEM_ARM}" "${CMAKE_OBJCOPY}"
    $<TARGET_FILE:osr_qemu_ram_post> image)

add_an386_test(osr_qemu_reset_history qemu_consecutive_watchdog_resets)
target_compile_definitions(osr_qemu_reset_history PRIVATE OSR_TEST_RESET_HISTORY=1)

add_an386_test(osr_qemu_mailbox_protocol qemu_mailbox_protocol)
target_compile_definitions(osr_qemu_mailbox_protocol PRIVATE OSR_TEST_MAILBOX_PROTOCOL=1)

set(port_guard 0)
foreach(reason IN ITEMS critical end priority grouping svc_vector pendsv_vector)
    math(EXPR port_guard "${port_guard} + 1")
    add_an386_test(osr_port_${reason} qemu_port_${reason})
    target_sources(osr_port_${reason} PRIVATE port_guard.c)
    target_compile_definitions(osr_port_${reason} PRIVATE OSR_ARM_UNIT=1 OSR_PORT_TEST=1 OSR_PORT_GUARD=${port_guard})
    target_link_options(osr_port_${reason} PRIVATE LINKER:--wrap=osr_boot_test_fail)
endforeach()

add_an386_test(osr_port_bounds qemu_port_bounds)
target_sources(osr_port_bounds PRIVATE port_bounds.c)
target_compile_definitions(osr_port_bounds PRIVATE OSR_ARM_UNIT=1 OSR_PORT_TEST=1)

add_an386_test(osr_port_fp qemu_port_fp)
target_sources(osr_port_fp PRIVATE port_fp.c)
target_compile_definitions(osr_port_fp PRIVATE OSR_ARM_UNIT=1 OSR_PORT_TEST=1)

add_an386_test(osr_qemu_mpu_switch qemu_mpu_task_switch)
target_compile_definitions(osr_qemu_mpu_switch PRIVATE OSR_TEST_MPU_SWITCH=1)
target_sources(osr_qemu_mpu_switch PRIVATE mpu_switch.c)

add_an386_test(osr_qemu_late_watchdog qemu_watchdog_late_pass)
target_compile_definitions(osr_qemu_late_watchdog PRIVATE OSR_TEST_LATE_WATCHDOG=1)

add_an386_test(osr_qemu_clock_drift qemu_clock_drift_reset)
target_compile_definitions(osr_qemu_clock_drift PRIVATE OSR_TEST_CLOCK_DRIFT=1)

add_an386_test(osr_qemu_brownout qemu_brownout_log_recovery)
target_compile_definitions(osr_qemu_brownout PRIVATE OSR_TEST_BROWNOUT=1)

add_an386_test(osr_qemu_mpu_repair qemu_mpu_repair_escalation)
target_compile_definitions(osr_qemu_mpu_repair PRIVATE OSR_TEST_MPU_REPAIR=1)

add_an386_test(osr_qemu_mpu_ctrl qemu_mpu_control_reset)
target_compile_definitions(osr_qemu_mpu_ctrl PRIVATE OSR_TEST_MPU_CTRL=1)

add_an386_test(osr_qemu_dynamic_mpu qemu_dynamic_mpu_repair)
target_compile_definitions(osr_qemu_dynamic_mpu PRIVATE OSR_TEST_MPU_SWITCH=1 OSR_TEST_DYNAMIC_MPU=1)
target_sources(osr_qemu_dynamic_mpu PRIVATE mpu_switch.c)
target_link_options(osr_qemu_dynamic_mpu PRIVATE "LINKER:--wrap=vTaskSwitchContext")

add_an386_test(osr_qemu_saved_mpu qemu_saved_mpu_reset)
target_compile_definitions(osr_qemu_saved_mpu PRIVATE OSR_TEST_SAVED_MPU=1)

foreach(slot IN ITEMS 3 4)
    add_an386_test(osr_qemu_mpu_stuck_${slot} qemu_mpu_repair_failed_slot_${slot})
    target_compile_definitions(osr_qemu_mpu_stuck_${slot} PRIVATE OSR_TEST_MPU_STUCK=${slot})
endforeach()

add_an386_test(osr_qemu_mpu_shadow qemu_mpu_shadow_corruption)
target_compile_definitions(osr_qemu_mpu_shadow PRIVATE OSR_TEST_MPU_SHADOW=1)

add_an386_test(osr_qemu_unknown_tcb qemu_uncreated_mpu_task_rejected)
target_compile_definitions(osr_qemu_unknown_tcb PRIVATE OSR_TEST_UNKNOWN_TCB=1)

add_an386_test(osr_qemu_arch qemu_arch_mpu_hardfault)
target_compile_definitions(osr_qemu_arch PRIVATE OSR_TEST_ARCH=1)
target_link_libraries(osr_qemu_arch PRIVATE opensafety::arch)

if(OPENSAFETY_ARM_COVERAGE)
    # Run each unit suite after POST in its own ARM image, before the scheduler.
    file(GLOB suites CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/unit/test_*.c")
    foreach(suite IN LISTS suites)
        get_filename_component(name "${suite}" NAME_WE)
        add_an386_test(osr_arm_${name} arm_${name})
        target_sources(osr_arm_${name} PRIVATE "${suite}")
        target_compile_definitions(osr_arm_${name} PRIVATE OSR_ARM_UNIT=1)
        target_link_libraries(osr_arm_${name} PRIVATE opensafety::arch)
        if(name STREQUAL "test_publish_failure")
            target_compile_definitions(osr_arm_${name} PRIVATE test_publish=__wrap_safety_mailbox_publish)
            target_link_options(osr_arm_${name} PRIVATE LINKER:--wrap=safety_mailbox_publish)
        endif()
    endforeach()
endif()

add_an386_test(osr_qemu_hal_rejection qemu_hal_rejection)
target_compile_definitions(osr_qemu_hal_rejection PRIVATE OSR_TEST_HAL_REJECTION=1)

function(add_monitor_case name)
    set(image osr_qemu_${name})
    add_an386_test(${image} qemu_${name})
    target_sources(${image} PRIVATE monitor_cases.c)
    target_compile_definitions(${image} PRIVATE OSR_MONITOR_CASES=1 ${ARGN})
endfunction()

add_monitor_case(mpu_boundaries OSR_TEST_MPU_MATRIX=1)
add_monitor_case(mpu_repair_matrix OSR_TEST_MPU_MATRIX=1 OSR_TEST_MATRIX_HOOK=1)
foreach(reason IN ITEMS NULL FULL SEALED)
    add_monitor_case(reject_${reason} OSR_TEST_CREATION_GUARD=1 OSR_GUARD_${reason}=1)
    target_link_options(osr_qemu_reject_${reason} PRIVATE "LINKER:--wrap=osr_boot_test_fail")
endforeach()
add_monitor_case(wdg_readback OSR_TEST_WDG_READBACK=1)
add_monitor_case(publish_failure OSR_TEST_PUBLISH_FAILURE=1)
target_link_options(osr_qemu_publish_failure PRIVATE "LINKER:--wrap=safety_mailbox_publish")
add_monitor_case(null_frame OSR_TEST_NULL_FRAME=1)
target_link_libraries(osr_qemu_null_frame PRIVATE opensafety::arch)

foreach(family IN ITEMS QUEUE EVENTS SEMAPHORE)
    add_an386_test(osr_kernel_${family} qemu_kernel_${family})
    target_sources(osr_kernel_${family} PRIVATE kernel_cases.c vendor_buffers.c)
    target_compile_definitions(osr_kernel_${family} PRIVATE OSR_KERNEL_CASES=1 OSR_KERNEL_${family}=1)
endforeach()

foreach(reason IN ITEMS priority dormant total bitmap count cursor tail sentinel
                        link cycle previous owner container wronglist missing current impersonate)
    add_an386_test(osr_sched_${reason} qemu_sched_${reason}_reset)
    target_compile_definitions(osr_sched_${reason} PRIVATE OSR_TEST_SCHEDULER=1 OSR_SCHED_${reason}=1)
endforeach()

set(acl_fault 0)
foreach(reason IN ITEMS extra lost privilege active mode reference)
    math(EXPR acl_fault "${acl_fault} + 1")
    add_an386_test(osr_acl_${reason} qemu_acl_${reason}_reset)
    target_compile_definitions(osr_acl_${reason} PRIVATE OSR_TEST_ACL_FAULT=${acl_fault})
endforeach()

function(add_acl_update_case reason)
    set(image osr_acl_update_${reason})
    add_an386_test(${image} qemu_acl_update_${reason}_reset)
    target_sources(${image} PRIVATE kernel_cases.c vendor_buffers.c)
    target_compile_definitions(${image} PRIVATE OSR_KERNEL_CASES=1 OSR_KERNEL_QUEUE=1
        OSR_TEST_ACL_UPDATE=1 ${ARGN})
endfunction()
add_acl_update_case(reference OSR_TEST_ACL_FAULT=6)
add_acl_update_case(pregrant OSR_TEST_PREGRANT=1)
add_acl_update_case(grant OSR_TEST_DROP_GRANT=1)
target_link_options(osr_acl_update_grant PRIVATE "LINKER:--wrap=vGrantAccessToKernelObject")
add_acl_update_case(revoke OSR_TEST_DROP_REVOKE=1)
target_link_options(osr_acl_update_revoke PRIVATE "LINKER:--wrap=vRevokeAccessToKernelObject")

# Isolate raw kernel / negative API tests from the monitored application.
if(OPENSAFETY_FREERTOS_COVERAGE)
    if(OSR_FAULT_PROFILE)
        add_an386_image(osr_vendor_fault)
        target_sources(osr_vendor_fault PRIVATE vendor_fault.c)
        target_compile_definitions(osr_vendor_fault PRIVATE OSR_ARM_UNIT=1 OSR_VENDOR_CASES=1)
        target_link_options(osr_vendor_fault PRIVATE LINKER:--wrap=osr_boot_test_fail)
    endif()
    add_an386_test(osr_vendor_cursor qemu_vendor_cursor)
    target_sources(osr_vendor_cursor PRIVATE vendor_cursor.c)
    target_compile_definitions(osr_vendor_cursor PRIVATE OSR_ARM_UNIT=1 OSR_VENDOR_CASES=1)
    add_an386_test(osr_vendor_priority qemu_vendor_priority)
    target_sources(osr_vendor_priority PRIVATE vendor_priority.c)
    target_compile_definitions(osr_vendor_priority PRIVATE OSR_ARM_UNIT=1 OSR_VENDOR_PRIORITY=1)
    add_an386_test(osr_vendor qemu_vendor)
    target_sources(osr_vendor PRIVATE vendor_cases.c)
    target_link_options(osr_vendor PRIVATE LINKER:--wrap=xTaskCheckForTimeOut LINKER:--wrap=vTaskPlaceOnEventList
        LINKER:--wrap=vPortEnterCritical LINKER:--wrap=xTaskResumeAll LINKER:--wrap=uxTaskResetEventItemValue)
    target_compile_definitions(osr_vendor PRIVATE OSR_ARM_UNIT=1 OSR_VENDOR_CASES=1)

    # One pristine boot per expected configASSERT. IDs are pinned source lines.
    add_an386_image(osr_vendor_assert)
    target_sources(osr_vendor_assert PRIVATE vendor_assert.c)
    target_compile_definitions(osr_vendor_assert PRIVATE OSR_ARM_UNIT=1 OSR_VENDOR_ASSERT=1)
    target_link_options(osr_vendor_assert PRIVATE LINKER:--wrap=osr_boot_test_fail)
    file(STRINGS vendor_assert.c guard_lines REGEX "^ +case [0-9]+:")
    foreach(line IN LISTS guard_lines)
        string(REGEX MATCH "[0-9]+" id "${line}")
        add_test(NAME qemu_assert_${id}
            COMMAND "${QEMU_SYSTEM_ARM}" -machine mps2-an386 -icount shift=3,sleep=off
            -display none -serial none -monitor none
            -semihosting-config enable=on,target=native,arg=${id} -kernel $<TARGET_FILE:osr_vendor_assert>)
        set_tests_properties(qemu_assert_${id} PROPERTIES TIMEOUT 10)
    endforeach()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS vendor_assert.c)
endif()
