/* SPDX-License-Identifier: Apache-2.0 */
#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"
#ifdef OSR_KERNEL_CASES
#include "kernel_cases.h"
#endif
#include "safety_timer.h"
#include "safety_io.h"
#include "mpu_monitor.h"
#ifdef OSR_MONITOR_CASES
#include "monitor_cases.h"
#endif
#include "safety/watchdog.h"
#include "safety/mailbox.h"
#include "safety/crc32.h"
#include "safety/channel_monitor.h"
#include "safety/ivt_monitor.h"

#ifdef OSR_TEST_ARCH
#include "arch/fault.h"
#include "arch/mpu.h"
#define ARCH_WITNESS 0xA4C4F017U
static volatile uint32_t fault_witness __attribute__((section(".noinit")));
extern const uint8_t osr_fault_pc[];
#endif

extern const uint8_t osr_vectors[];
extern const uint8_t osr_vectors_end[];
#define SCB_VTOR (*(volatile const uint32_t *)0xE000ED08UL)
static uint32_t vector_crc;
#ifdef OSR_TEST_IVT_CRC
static uint32_t vector_copy[48] __attribute__((aligned(256)));
#define CHECKED_VECTORS ((const uint8_t *)vector_copy)
#else
#define CHECKED_VECTORS osr_vectors
#endif
#ifdef OSR_TEST_SAVED_MPU
static volatile uint32_t saved_map_witness __attribute__((section(".noinit")));
#define SAVED_MAP_WITNESS 0xDA7104ABU
#endif
#ifdef OSR_TEST_MPU_CTRL
static volatile uint32_t ctrl_witness __attribute__((section(".noinit")));
#define CTRL_WITNESS 0x4354524CU
#endif
#ifdef OSR_TEST_BROWNOUT
#include "safety/brownout.h"
static volatile safety_bod_pending_t bod_event __attribute__((section(".noinit")));
static volatile safety_reset_history_t bod_history __attribute__((section(".noinit")));
static volatile uint32_t bod_words[SAFETY_BOD_SLOT_WORDS] __attribute__((section(".noinit")));
static volatile uint32_t bod_phase __attribute__((section(".noinit")));
#endif
#ifdef OSR_TEST_CLOCK_DRIFT
#include "safety/clock_monitor.h"
static safety_clock_monitor_t clock_monitor;
static uint32_t clock_samples;
static volatile uint32_t clock_witness __attribute__((section(".noinit")));
#define CLOCK_WITNESS 0xC107D31FU
#endif
#ifdef OSR_TEST_RESET_HISTORY
#include "safety/reset_history.h"
/* QEMU starts SRAM at zero. Only the watchdog NMI advances this test oracle. */
static volatile uint32_t timeout_count __attribute__((section(".noinit")));
static volatile uint32_t level3_reset __attribute__((section(".noinit")));
static volatile safety_reset_history_t history __attribute__((section(".noinit")));
#endif
#ifdef OSR_TEST_DEVICE_FAULT
static volatile uint32_t device_witness __attribute__((section(".noinit")));
#define DEVICE_WITNESS 0x427511ABU
#endif
#ifdef OSR_TEST_LATE_WATCHDOG
static volatile uint32_t late_witness __attribute__((section(".noinit")));
#define LATE_WITNESS 0xCD113762U
#endif
static safety_wdg_t watchdog;
#define CHECK_VECTOR 1U
#define CHECK_CHANNEL_RESPONSE 2U
#define CHECK_PERIPHERAL_MPU 4U
#ifdef OSR_TEST_STALL_RESET
#define STALL_WITNESS 0x57A11963U
static volatile uint32_t stall_witness __attribute__((section(".noinit")));
static volatile bool monitor_stalled;
#endif
#ifdef OSR_TEST_IVT_RESET
/* Survives SYSRESETREQ. Written only in the Level 3 reset callback. */
#define RESET_WITNESS 0x3AF41927UL
static volatile uint32_t reset_witness __attribute__((section(".noinit")));
#endif

extern const uint32_t __image_crc;
bool osr_image_valid(uint32_t first_word);
bool osr_image_valid(uint32_t first_word)
{
    const uintptr_t remaining_start = sizeof(first_word);
    uint32_t crc = safety_crc32_update(SAFETY_CRC32_INIT, (const uint8_t *)&first_word,
                                       sizeof(first_word));
    crc = safety_crc32_update(crc, (const uint8_t *)remaining_start,
                              (uintptr_t)&__image_crc - remaining_start);
    return safety_crc32_final(crc) == __image_crc;
}

static size_t vector_bytes(void)
{
    return (size_t)((uintptr_t)osr_vectors_end - (uintptr_t)osr_vectors);
}

#define TASK_STACK_BYTES 512U
#define PROBE_REGION_BYTES 128U
#define INITIALIZED_WORD UINT32_C(0x12345678)
#define MPU_CTRL (*(volatile const uint32_t *)UINT32_C(0xE000ED94))

static StackType_t probe_stack[TASK_STACK_BYTES / sizeof(StackType_t)]
    __attribute__((aligned(TASK_STACK_BYTES)));
static StaticTask_t probe_tcb;
#define VERIFIER_DEPTH 256U
static StackType_t verifier_stack[VERIFIER_DEPTH] __attribute__((aligned(1024)));
static StaticTask_t verifier_tcb;
static volatile union
{
    struct
    {
        safety_channel_storage_t channel;
        uint32_t sender_clock_ms;
        uint32_t progress;
#ifdef OSR_KERNEL_CASES
        TaskHandle_t verifier;
#endif
    } frame;
    uint8_t region[PROBE_REGION_BYTES];
} shared __attribute__((aligned(PROBE_REGION_BYTES)));
SAFETY_STATIC_ASSERT(sizeof(shared) == PROBE_REGION_BYTES, shared_region_size);
/* IRQ8 updates the QM clock mirror. The verifier uses its own timer value. */
static uint32_t publisher_ms(void)
{
    return shared.frame.sender_clock_ms;
}

static const safety_channel_config_t sample_channel = {
    .storage = &shared.frame.channel, .schema_id = 1U, .sender_ms = publisher_ms,
    .max_age_ms = SAFETY_MAILBOX_MAX_AGE_MS, .failure_limit = SAFETY_MAILBOX_FAILURE_LIMIT
};
static TaskHandle_t probe_handle;
static safety_channel_monitor_t monitor;
static volatile safety_ss_level_t notified_level;
static volatile bool stop_requested;
static volatile uint32_t accepted;
static volatile uint32_t rejected_count;

static volatile uint32_t initialized_word = INITIALIZED_WORD;

static void semihost_call(uint32_t operation, const void *argument)
{
    register uint32_t r0 __asm__("r0") = operation;
    register const void *r1 __asm__("r1") = argument;
    __asm__ volatile("bkpt 0xab" : "+r"(r0) : "r"(r1) : "memory");
}

#ifdef OSR_COVERAGE
#include <gcov.h>
extern uint8_t __qm_counters[512];

extern const struct gcov_info *const __gcov_info_start[];
extern const struct gcov_info *const __gcov_info_end[];

static void emit_bytes(const void *data, unsigned size, void *arg)
{
    static const char digits[] = "0123456789abcdef";
    const uint8_t *bytes = data;
    char text[65];
    (void)arg;
    while (size != 0U)
    {
        unsigned n = (size < 32U) ? size : 32U;
        for (unsigned i = 0U; i < n; i++)
        {
            text[2U * i] = digits[bytes[i] >> 4U];
            text[(2U * i) + 1U] = digits[bytes[i] & 15U];
        }
        text[2U * n] = '\0';
        semihost_call(4U, text);
        bytes += n;
        size -= n;
    }
}

static void emit_filename(const char *file, void *arg)
{
    __gcov_filename_to_gcfn(file, emit_bytes, arg);
}

static void *gcov_allocate(unsigned size, void *arg)
{
    /* Fixed-size arc and condition counters require no allocation. */
    (void)size;
    (void)arg;
    osr_boot_test_fail();
}

static void emit_profile(void)
{
    __asm__ volatile("cpsid i" ::: "memory");
    semihost_call(4U, "\nGCOV:");
    for (const struct gcov_info *const *p = __gcov_info_start; p != __gcov_info_end; ++p)
    {
        __gcov_info_to_gcda(*p, emit_filename, emit_bytes, gcov_allocate, NULL);
    }
    semihost_call(4U, ":END\n");
}
#endif

static void finish(const char *message, uint32_t exit_code)
    __attribute__((noreturn));

static void finish(const char *message, uint32_t exit_code)
{
    const uint32_t exit_args[] = { 0x20026U, exit_code };

#ifdef OSR_COVERAGE
    if (exit_code == 0U)
    {
        emit_profile();
    }
#endif
    semihost_call(0x04U, message);  /* SYS_WRITE0 */
    semihost_call(0x20U, exit_args); /* SYS_EXIT_EXTENDED */
    for (;;)
    {
        __asm__ volatile("wfi");
    }
}

#ifdef OSR_VENDOR_TICK
volatile uint32_t *osr_test_tick;
volatile unsigned long *osr_test_ready, *osr_test_count;
volatile int8_t *osr_test_rx, *osr_test_tx;
int8_t **osr_test_head;
struct tskTaskControlBlock **osr_test_holder;
volatile uint8_t *osr_test_notification;
struct xLIST_ITEM *osr_test_event, *osr_test_state;
#endif
#if defined(OSR_VENDOR_CASES) || defined(OSR_VENDOR_ASSERT) || defined(OSR_VENDOR_PRIORITY) || defined(OSR_PORT_TEST)
void osr_vendor_pass(void) __attribute__((noreturn));
void osr_vendor_pass(void)
{
    finish("FreeRTOS API checks passed\n", 0U);
}
#endif

#ifdef OSR_MONITOR_CASES
void osr_case_pass(void)
{
    finish("Monitor fault injection checks passed\n", 0U);
}
#endif

void osr_boot_test_fail(void)
{
    finish("OpenSafetyRTOS Cortex-M4 boot failed\n", 1U);
}

void vApplicationGetIdleTaskMemory(StaticTask_t **tcb, StackType_t **stack,
                                  configSTACK_DEPTH_TYPE *depth)
{
    static StaticTask_t idle_tcb;
    static StackType_t idle_stack[configMINIMAL_STACK_SIZE];

    if (!mps2_mpu_register_task(&idle_tcb, idle_stack, configMINIMAL_STACK_SIZE, NULL, NULL, 0U, 0U))
    {
        osr_boot_test_fail();
    }
    *tcb = &idle_tcb;
    *stack = idle_stack;
    *depth = configMINIMAL_STACK_SIZE;
}

/* On the pinned eight-region port, static region 4 covers the 512 MiB
 * peripheral window. Task-switch regions 0..3 have lower priority. */
#define MPU_SELECT (*(volatile uint32_t *)0xE000ED98UL)
#define MPU_BASE   (*(volatile const uint32_t *)0xE000ED9CUL)
#define MPU_ATTR   (*(volatile uint32_t *)0xE000EDA0UL)
#define PRIV_DEVICE_ATTR (portMPU_REGION_PRIVILEGED_READ_WRITE | portMPU_REGION_EXECUTE_NEVER | \
                          (28U << 1U) | 1U)
SAFETY_STATIC_ASSERT(portGENERAL_PERIPHERALS_REGION == 4U, port_peripheral_slot);

static bool peripheral_policy(bool install)
{
    const uint32_t selected = MPU_SELECT;
    MPU_SELECT = portGENERAL_PERIPHERALS_REGION;
    if (install)
    {
        MPU_ATTR = PRIV_DEVICE_ATTR;
        __asm__ volatile("dsb\n\tisb" ::: "memory");
    }
    const bool valid = ((MPU_CTRL & 1U) != 0U) &&
        ((MPU_BASE & 0xFFFFFFE0UL) == 0x40000000UL) && (MPU_ATTR == PRIV_DEVICE_ATTR);
    MPU_SELECT = selected;
    return valid;
}

#if defined(OSR_TEST_SCHEDULER) || defined(OSR_TEST_MPU_STUCK) || defined(OSR_TEST_MPU_SHADOW) || (defined(OSR_TEST_ACL_FAULT) && !defined(OSR_TEST_ACL_UPDATE))
#define OSR_FATAL_MPU_TEST
#endif
#ifdef OSR_FATAL_MPU_TEST
#define MPU_FATAL_WITNESS 0xFA17A386U
static volatile uint32_t fatal_witness __attribute__((section(".noinit")));
static volatile bool injection_armed;

#ifdef OSR_TEST_MPU_STUCK
static volatile uint32_t original_attr;
static volatile uint32_t repair_attempts;

void osr_mpu_after_write(uint32_t slot)
{
    /* Verify the real write first, then emulate a bit stuck at zero before
     * the monitor performs its own readback. */
    if (slot != OSR_TEST_MPU_STUCK || MPU_SELECT != slot || MPU_ATTR != original_attr)
    {
        osr_boot_test_fail();
    }
    repair_attempts++;
    MPU_ATTR = original_attr & ~portMPU_REGION_EXECUTE_NEVER;
    __asm__ volatile("dsb\n\tisb" ::: "memory");
}
#else
void osr_corrupt_mpu_shadow(void);
#endif

static void inject_fatal_mpu_fault(void)
{
    if (mps2_acl_set(&monitor.state, probe_handle, true) ||
        mps2_mpu_monitor_check(&monitor.state, 0U) != SAFETY_OK)
    {
        osr_boot_test_fail();
    }
#ifdef OSR_TEST_MPU_STUCK
    MPU_SELECT = OSR_TEST_MPU_STUCK;
    original_attr = MPU_ATTR;
    MPU_ATTR = original_attr & ~portMPU_REGION_EXECUTE_NEVER;
    __asm__ volatile("dsb\n\tisb" ::: "memory");
    if (MPU_ATTR == original_attr)
    {
        osr_boot_test_fail();
    }
#elif defined(OSR_TEST_SCHEDULER)
    osr_scheduler_inject();
    __asm__ volatile("dsb" ::: "memory");
#elif defined(OSR_TEST_ACL_FAULT)
    volatile uint32_t *word = osr_acl_fault_word();
    const uint32_t original = *word;
#if OSR_TEST_ACL_FAULT == 1
    /* Add access to the verifier without scheduling the corrupted task. */
    const uint32_t bit = 1U << ((uintptr_t)xTaskGetCurrentTaskHandle() - 1U);
    if ((original & bit) != 0U) { osr_boot_test_fail(); }
#elif OSR_TEST_ACL_FAULT == 2
    const uint32_t bit = 1U << ((uintptr_t)probe_handle - 1U);
    if ((original & bit) == 0U) { osr_boot_test_fail(); }
#elif OSR_TEST_ACL_FAULT == 3
    const uint32_t bit = portTASK_IS_PRIVILEGED_FLAG;
#else
    const uint32_t bit = 1U << 31U;
#endif
    *word = original ^ bit;
    __asm__ volatile("dsb" ::: "memory");
    if (*word != (original ^ bit)) { osr_boot_test_fail(); }
#else
    osr_corrupt_mpu_shadow();
#endif
    injection_armed = true;
}

static void verify_fatal_mpu_reset(void)
{
    uint32_t ipsr;
    __asm__ volatile("mrs %0, ipsr" : "=r"(ipsr));
    if (!injection_armed || ipsr != 24U || mps2_output_enabled() ||
        notified_level != SAFETY_SS_LEVEL3_EMERGENCY_RESET ||
        monitor.state.level != SAFETY_SS_LEVEL3_EMERGENCY_RESET)
    {
        osr_boot_test_fail();
    }
#ifdef OSR_TEST_MPU_STUCK
    MPU_SELECT = OSR_TEST_MPU_STUCK;
    if (repair_attempts != 1U || mps2_mpu_fault_count(OSR_TEST_MPU_STUCK) != 1U ||
        MPU_ATTR != (original_attr & ~portMPU_REGION_EXECUTE_NEVER))
    {
        osr_boot_test_fail();
    }
#else
    /* A damaged map must never be applied to the live peripheral region. */
    if (!peripheral_policy(false) || mps2_mpu_fault_count(4U) != 0U)
    {
        osr_boot_test_fail();
    }
#endif
    fatal_witness = MPU_FATAL_WITNESS;
    __asm__ volatile("dsb" ::: "memory");
}
#endif

static void unprivileged_probe(void *argument)
{
#ifdef OSR_KERNEL_CASES
    osr_kernel_probe(argument, &shared.frame.progress, shared.frame.verifier);
#endif
    uint32_t control;
    (void)argument;

    __asm__ volatile("mrs %0, control" : "=r"(control));
    if ((control & 1U) != 0U)
    {
        shared.frame.progress = 1U;
        vTaskDelay(2U);
        __asm__ volatile("mrs %0, control" : "=r"(control));
        if ((control & 1U) != 0U)
        {
#ifdef OSR_TEST_DEVICE_FAULT
            /* Read-only access to Timer1 must fault before returning a value. */
            (void)*(volatile const uint32_t *)0x40001004UL;
            osr_boot_test_fail();
#endif
            const uint8_t sample = 37U;
            if (safety_channel_send(&sample_channel, &sample, sizeof(sample)) != SAFETY_OK)
            {
                osr_boot_test_fail();
            }
            shared.frame.progress = 2U;
        }
    }

    for (;;)
    {
        vTaskDelay(10U);
    }
}

static bool sample_valid(void *ctx, const uint8_t *data, uint32_t len, uint32_t schema)
{
    (void)ctx;
    return schema == 1U && len == 1U && data[0] <= 100U;
}

static void request_stop(void *ctx)
{
    (void)ctx;
    stop_requested = true;
}

void osr_watchdog_nmi(void);
void osr_watchdog_nmi(void)
{
#ifdef OSR_TEST_STALL_RESET
    bool output_was_safe = !mps2_output_enabled();
#endif
    mps2_output_set_enabled(false);
    if (!mps2_watchdog_first_timeout())
    {
        osr_boot_test_fail();
    }
#ifdef OSR_TEST_STALL_RESET
    if (!monitor_stalled || !output_was_safe || accepted == 0U ||
        rejected_count != SAFETY_MAILBOX_FAILURE_LIMIT || !stop_requested)
    {
        osr_boot_test_fail();
    }
    stall_witness = STALL_WITNESS;
    __asm__ volatile("dsb" ::: "memory");
#endif
#ifdef OSR_TEST_RESET_HISTORY
    timeout_count++;
    __asm__ volatile("dsb" ::: "memory");
#endif
    /* Leave the interrupt asserted for the peripheral's second timeout. */
    for (;;)
    {
        __asm__ volatile("wfi");
    }
}

#ifdef OSR_TEST_ACL_UPDATE
#define ACL_UPDATE_WITNESS 0xAC1F0001U
static volatile uint32_t acl_update_witness __attribute__((section(".noinit")));
static volatile bool acl_update_armed;
#if defined(OSR_TEST_DROP_GRANT) || defined(OSR_TEST_DROP_REVOKE)
static volatile bool write_dropped;
#ifdef OSR_TEST_DROP_GRANT
#define DROP_WRITE __wrap_vGrantAccessToKernelObject
#else
#define DROP_WRITE __wrap_vRevokeAccessToKernelObject
#endif
void DROP_WRITE(TaskHandle_t task, int32_t object);
void DROP_WRITE(TaskHandle_t task, int32_t object)
{
    if (!acl_update_armed || task != probe_handle || object <= 0 || write_dropped)
    {
        osr_boot_test_fail();
    }
    write_dropped = true;
}
#endif

static void inject_acl_update_fault(void *object)
{
    (void)object;
    vTaskSuspend(probe_handle);
    if (mps2_mpu_monitor_check(&monitor.state, 0U) != SAFETY_OK)
    {
        osr_boot_test_fail();
    }
#ifdef OSR_TEST_PREGRANT
    /* A stray live grant must not be reclassified as an authorized write. */
    vGrantAccessToKernelObject(probe_handle, (int32_t)object);
#elif defined(OSR_TEST_ACL_FAULT)
    *osr_acl_fault_word() ^= 1U;
#elif defined(OSR_TEST_DROP_REVOKE)
    if (!mps2_acl_set(&monitor.state, probe_handle, true))
    {
        osr_boot_test_fail();
    }
#endif
    mps2_output_set_enabled(true);
    acl_update_armed = mps2_output_enabled();
#ifdef OSR_TEST_DROP_REVOKE
    (void)mps2_acl_set(&monitor.state, probe_handle, false);
#else
    (void)mps2_acl_set(&monitor.state, probe_handle, true);
#endif
    osr_boot_test_fail();
}
#endif

static void system_reset(void *ctx)
{
    volatile uint32_t * const aircr = (volatile uint32_t *)0xE000ED0CUL;
    (void)ctx;
    __asm__ volatile("cpsid i\n\tdsb" ::: "memory");
#ifdef OSR_TEST_ARCH
    const safety_fault_record_t *record = safety_fault_get_record();
    if ((notified_level != SAFETY_SS_LEVEL3_EMERGENCY_RESET) ||
        (record->magic != SAFETY_FAULT_RECORD_MAGIC) ||
        ((record->cfsr & (1UL << 16U)) == 0U) || /* UNDEFINSTR */
        ((record->hfsr & (1UL << 30U)) == 0U) || /* FORCED */
        (record->stacked_pc != (uintptr_t)osr_fault_pc))
    {
        osr_boot_test_fail();
    }
    fault_witness = ARCH_WITNESS;
    __asm__ volatile("dsb" ::: "memory");
#endif
#ifdef OSR_TEST_IVT_RESET
    if (notified_level != SAFETY_SS_LEVEL3_EMERGENCY_RESET)
    {
        osr_boot_test_fail();
    }
    if (mps2_output_enabled() ||
        safety_ivt_check(SCB_VTOR, CHECKED_VECTORS, vector_bytes(), vector_crc) != SAFETY_ERR_INTEGRITY)
    {
        osr_boot_test_fail();
    }
#ifdef OSR_TEST_IVT_CRC
    if (SCB_VTOR != (uintptr_t)vector_copy || vector_copy[7] != 1U) { osr_boot_test_fail(); }
#endif
    reset_witness = RESET_WITNESS;
    __asm__ volatile("dsb" ::: "memory");
#endif
#ifdef OSR_TEST_DEVICE_FAULT
    if (notified_level != SAFETY_SS_LEVEL3_EMERGENCY_RESET)
    {
        osr_boot_test_fail();
    }
    device_witness = DEVICE_WITNESS;
    __asm__ volatile("dsb" ::: "memory");
#endif
#ifdef OSR_TEST_RESET_HISTORY
    if (timeout_count != 3U || notified_level != SAFETY_SS_LEVEL3_EMERGENCY_RESET ||
        mps2_output_enabled())
    {
        osr_boot_test_fail();
    }
    level3_reset = 1U;
    __asm__ volatile("dsb" ::: "memory");
#endif
#ifdef OSR_TEST_LATE_WATCHDOG
    if (!watchdog.deadline_missed || notified_level != SAFETY_SS_LEVEL3_EMERGENCY_RESET ||
        mps2_output_enabled())
    {
        osr_boot_test_fail();
    }
    late_witness = LATE_WITNESS;
    __asm__ volatile("dsb" ::: "memory");
#endif
#ifdef OSR_TEST_CLOCK_DRIFT
    if (clock_samples != 5U || clock_monitor.consecutive_faults != 3U ||
        notified_level != SAFETY_SS_LEVEL3_EMERGENCY_RESET || mps2_output_enabled())
    {
        osr_boot_test_fail();
    }
    clock_witness = CLOCK_WITNESS;
    __asm__ volatile("dsb" ::: "memory");
#endif
#ifdef OSR_TEST_BROWNOUT
    if (bod_phase != 0U || bod_event.cause != SAFETY_RESET_BROWNOUT ||
        notified_level != SAFETY_SS_LEVEL3_EMERGENCY_RESET || mps2_output_enabled())
    {
        osr_boot_test_fail();
    }
    bod_phase = 1U;
    __asm__ volatile("dsb" ::: "memory");
#endif
#ifdef OSR_TEST_MPU_CTRL
    if (notified_level != SAFETY_SS_LEVEL3_EMERGENCY_RESET || mps2_output_enabled() ||
        (MPU_CTRL & 2U) == 0U)
    {
        osr_boot_test_fail();
    }
    ctrl_witness = CTRL_WITNESS;
    __asm__ volatile("dsb" ::: "memory");
#endif
#ifdef OSR_TEST_SAVED_MPU
    if (notified_level != SAFETY_SS_LEVEL3_EMERGENCY_RESET || mps2_output_enabled() ||
        !peripheral_policy(false))
    {
        osr_boot_test_fail();
    }
    saved_map_witness = SAVED_MAP_WITNESS;
    __asm__ volatile("dsb" ::: "memory");
#endif
#ifdef OSR_FATAL_MPU_TEST
    verify_fatal_mpu_reset();
#endif
#ifdef OSR_TEST_ACL_UPDATE
    if (!acl_update_armed || mps2_output_enabled() ||
        monitor.state.level != SAFETY_SS_LEVEL3_EMERGENCY_RESET ||
        notified_level != SAFETY_SS_LEVEL3_EMERGENCY_RESET)
    {
        osr_boot_test_fail();
    }
#if defined(OSR_TEST_DROP_GRANT) || defined(OSR_TEST_DROP_REVOKE)
    if (!write_dropped) { osr_boot_test_fail(); }
#endif
    acl_update_witness = ACL_UPDATE_WITNESS;
    __asm__ volatile("dsb" ::: "memory");
#endif
    *aircr = 0x05FA0004UL | (*aircr & 0x700U);
    __asm__ volatile("dsb" ::: "memory");
    for (;;)
    {
        __asm__ volatile("wfi");
    }
}

void osr_memmanage(void);
void osr_memmanage(void)
{
#ifdef OSR_TEST_DEVICE_FAULT
    const uint32_t cfsr = *(volatile const uint32_t *)0xE000ED28UL;
    const uint32_t address = *(volatile const uint32_t *)0xE000ED34UL;
    if ((cfsr & 0xFFU) != 0x82U || address != 0x40001004UL)
    {
        osr_boot_test_fail();
    }
#endif
    (void)safety_ss_enter(&monitor.state, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
    system_reset(NULL);
}

static void notify_level(void *ctx, safety_ss_level_t level)
{
    (void)ctx;
    if (level >= SAFETY_SS_LEVEL2_CONTROLLED_STOP)
    {
        mps2_output_set_enabled(false);
    }
    notified_level = level;
}

#ifdef OSR_TEST_BROWNOUT
void osr_bod_interrupt(void);
void osr_bod_interrupt(void)
{
    uint32_t ipsr;
    __asm__ volatile("mrs %0, ipsr" : "=r"(ipsr));
    if (ipsr != 25U || !mps2_output_enabled())
    {
        osr_boot_test_fail();
    }
    safety_bod_irq_handler(&bod_event, 0U, 1234U, &bod_history, &monitor.state);
    osr_boot_test_fail();
}

static bool bod_read(void *ctx, uint32_t slot, uint32_t word, uint32_t *out)
{
    (void)ctx;
    if (slot != 0U || word >= SAFETY_BOD_SLOT_WORDS)
    {
        return false;
    }
    *out = bod_words[word];
    return true;
}

static bool bod_write(void *ctx, uint32_t slot, uint32_t word, uint32_t value)
{
    (void)ctx;
    if (slot != 0U || word >= SAFETY_BOD_SLOT_WORDS)
    {
        return false;
    }
    bod_words[word] = value;
    if (bod_phase == 1U && word == 1U)
    {
        bod_phase = 2U;
        __asm__ volatile("dsb" ::: "memory");
        *(volatile uint32_t *)0xE000ED0CUL = 0x05FA0004U;
        __asm__ volatile("dsb" ::: "memory");
        for (;;) { __asm__ volatile("wfi"); }
    }
    return true;
}
#endif

static void monitor_cycle(uint32_t now_ms)
{
    uint8_t sample = 0U;
    safety_status_t status;
    const safety_status_t mpu_status = mps2_mpu_monitor_check(&monitor.state, now_ms);
#ifdef OSR_FATAL_MPU_TEST
    /* The monitor itself must request reset on its first pass. */
    osr_boot_test_fail();
#endif
    if (mpu_status == SAFETY_ERR_MPU_TRANSITION)
    {
        return;
    }
    if (mpu_status == SAFETY_ERR_STATE || !peripheral_policy(false) ||
        safety_ivt_check(SCB_VTOR, CHECKED_VECTORS, vector_bytes(), vector_crc) != SAFETY_OK)
    {
        (void)safety_ss_enter(&monitor.state, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
        osr_boot_test_fail();
    }
    if (safety_wdg_checkpoint(&watchdog, CHECK_PERIPHERAL_MPU) != SAFETY_OK ||
        safety_wdg_checkpoint(&watchdog, CHECK_VECTOR) != SAFETY_OK)
    {
        osr_boot_test_fail();
    }
#ifdef OSR_TEST_CLOCK_DRIFT
    /* Timer1 counts down at 25 MHz. The fixture supplies reference readings
     * at each 2 ms IRQ, then increases their increment to inject drift. */
    const uint32_t primary = ~*(volatile const uint32_t *)0x40001004UL;
    static uint32_t reference;
    clock_samples++;
    if (clock_samples == 1U)
    {
        if (safety_clock_monitor_init(&clock_monitor, 25000000U, 1000000U,
                                      primary, reference) != SAFETY_OK)
        {
            osr_boot_test_fail();
        }
    }
    else
    {
        reference += clock_samples == 2U ? 2000U : 2400U;
        const safety_status_t result = safety_clock_monitor_check(&clock_monitor, &monitor.state,
                                                                   primary, reference);
        if (clock_samples == 2U)
        {
            if (result != SAFETY_OK || !mps2_output_enabled())
            {
                osr_boot_test_fail();
            }
        }
        else if (result != SAFETY_ERR_CLOCK_DEVIATION || !stop_requested ||
                 notified_level != SAFETY_SS_LEVEL2_CONTROLLED_STOP || mps2_output_enabled())
        {
            osr_boot_test_fail();
        }
    }
#endif
    if (!stop_requested)
    {
        shared.frame.sender_clock_ms = now_ms;
        status = safety_channel_receive(&monitor, now_ms, &sample, sizeof(sample), NULL);
        if (status == SAFETY_OK && sample == 37U)
        {
            accepted++;
            /* A valid message only clears channel faults. Preserve a new
             * MPU degradation for this pass without skipping reception. */
            if (mpu_status == SAFETY_ERR_INTEGRITY &&
                monitor.state.level == SAFETY_SS_LEVEL0_NORMAL)
            {
                (void)safety_ss_enter(&monitor.state, SAFETY_SS_LEVEL1_DEGRADED);
            }
        }
        else if (status == (now_ms > SAFETY_MAILBOX_MAX_AGE_MS ? SAFETY_ERR_STALE : SAFETY_ERR_SEQUENCE))
        {
            rejected_count++;
            if (rejected_count < SAFETY_MAILBOX_FAILURE_LIMIT &&
                notified_level != SAFETY_SS_LEVEL1_DEGRADED)
            {
                osr_boot_test_fail();
            }
        }
        else
        {
            osr_boot_test_fail();
        }
    }
    if (stop_requested && mps2_output_enabled())
    {
        system_reset(NULL);
    }
#ifdef OSR_TEST_LATE_WATCHDOG
    /* Delay completion while the independent elapsed counter keeps advancing. */
    while (mps2_safety_timer_now_ms() - now_ms <= SAFETY_WDG_KICK_PERIOD_MS)
    {
        __asm__ volatile("nop");
    }
#endif
    if (safety_wdg_checkpoint(&watchdog, CHECK_CHANNEL_RESPONSE) != SAFETY_OK ||
        safety_wdg_cycle_end_at(&watchdog, mps2_safety_timer_now_ms()) != SAFETY_OK)
    {
        (void)safety_ss_enter(&monitor.state, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
        osr_boot_test_fail();
    }
#ifdef OSR_TEST_STALL_RESET
    /* Stay in IRQ8 after several complete watchdog windows. NMI must still run. */
    if (stop_requested && now_ms >= 2U * SAFETY_WDG_TIMEOUT_MS)
    {
        monitor_stalled = true;
        for (;;)
        {
            __asm__ volatile("wfi");
        }
    }
#endif
}

#ifdef OSR_TEST_MPU_SWITCH
void osr_switch_create(void);
void osr_switch_run(safety_ss_t *state);
void osr_switch_pass(void);
void osr_switch_pass(void)
{
#ifdef OSR_TEST_DYNAMIC_MPU
    if (!stop_requested || mps2_output_enabled())
    {
        osr_boot_test_fail();
    }
    finish("Both task maps restored across slots 0-3; third slot 0 fault stopped output\n", 0U);
#endif
    finish("MPU private, mailbox, stack and static regions verified across A-B-A\n", 0U);
}
#endif

#ifdef OSR_TEST_MPU_REPAIR
static volatile uint32_t repairs;

static void verify_repair(uint32_t now_ms)
{
    const uint32_t pass = repairs + 1U;
    const safety_ss_level_t expected = pass < 3U ? SAFETY_SS_LEVEL1_DEGRADED :
                                                   SAFETY_SS_LEVEL2_CONTROLLED_STOP;
    if (mps2_mpu_monitor_check(&monitor.state, now_ms) != SAFETY_ERR_INTEGRITY ||
        !peripheral_policy(false) || mps2_mpu_fault_count(4U) != pass ||
        notified_level != expected || monitor.state.level != expected ||
        stop_requested != (pass == 3U) || mps2_output_enabled() != (pass < 3U))
    {
        osr_boot_test_fail();
    }
    repairs = pass;
}

static void inject_mpu_faults(void)
{
    for (uint32_t i = 0U; i < 3U; i++)
    {
        MPU_SELECT = portGENERAL_PERIPHERALS_REGION;
        MPU_ATTR = PRIV_DEVICE_ATTR ^ (1UL << 25U);
        __asm__ volatile("dsb\n\tisb" ::: "memory");
        if (peripheral_policy(false))
        {
            osr_boot_test_fail();
        }
        if (i == 0U && !mps2_safety_timer_start(2U, verify_repair, osr_boot_test_fail))
        {
            osr_boot_test_fail();
        }
        while (repairs == i)
        {
            __asm__ volatile("wfi");
        }
    }
    finish("IRQ8 repaired three MPU faults and inhibited output on the third pass\n", 0U);
}
#endif

static void verify_scheduler(void *argument)
{
    (void)argument;

    /* This privileged verifier is the first and highest-priority task.
     * Install the AN386 device policy before releasing the QM publisher. */
#ifdef OSR_TEST_UNKNOWN_TCB
    if (!peripheral_policy(true) || mps2_mpu_monitor_init() || mps2_output_enabled())
    {
        osr_boot_test_fail();
    }
    finish("MPU registration rejected uncreated task storage before QM release\n", 0U);
#endif
    if (!peripheral_policy(true) || !mps2_mpu_monitor_init())
    {
        osr_boot_test_fail();
    }
#ifdef OSR_TEST_MPU_SWITCH
#ifdef OSR_TEST_DYNAMIC_MPU
    mps2_output_set_enabled(true);
    if (!mps2_output_enabled())
    {
        osr_boot_test_fail();
    }
#endif
    osr_switch_run(&monitor.state);
#endif
#ifdef OSR_KERNEL_CASES
#ifdef OSR_TEST_ACL_UPDATE
    inject_acl_update_fault(argument);
#endif
    shared.frame.verifier = xTaskGetCurrentTaskHandle();
    osr_kernel_verify(probe_handle, &shared.frame.progress, argument, &monitor.state);
    if (mps2_mpu_monitor_check(&monitor.state, 20U) != SAFETY_OK || mps2_output_enabled())
    {
        osr_boot_test_fail();
    }
    finish("FreeRTOS syscall and resume checks passed\n", 0U);
#endif
    vTaskDelay(10U);
    if ((MPU_CTRL & 1U) == 0U || shared.frame.progress != 2U)
    {
        osr_boot_test_fail();
    }

    mps2_output_set_enabled(true);
    if (!mps2_output_enabled())
    {
        osr_boot_test_fail();
    }

    /* Model a QM critical section: SysTick/PendSV are masked but IRQ8
     * must still validate the mailbox and detect a stalled publisher. */
    taskENTER_CRITICAL();
#ifdef OSR_TEST_MPU_REPAIR
    inject_mpu_faults();
#endif
#ifdef OSR_TEST_BROWNOUT
    /* Synthetic BOD input on IRQ9 while the QM interrupt mask is active. */
    *(volatile uint8_t *)0xE000E409UL = 0U;
    *(volatile uint32_t *)0xE000E100UL = 1U << 9;
    *(volatile uint32_t *)0xE000E200UL = 1U << 9;
    __asm__ volatile("dsb\n\tisb" ::: "memory");
    osr_boot_test_fail();
#endif
#ifdef OSR_TEST_MPU_CTRL
    /* Change HFNMIENA while keeping the MPU enabled. */
    if ((MPU_CTRL & 2U) != 0U)
    {
        osr_boot_test_fail();
    }
    *(volatile uint32_t *)0xE000ED94UL = MPU_CTRL | 2U;
    __asm__ volatile("dsb\n\tisb" ::: "memory");
#endif
#ifdef OSR_TEST_SAVED_MPU
    /* The inactive publisher would reload a corrupted stack on its next dispatch. */
    /* Unknown and running tasks must both be rejected before injection. */
    if (mps2_corrupt_saved_stack(NULL) || mps2_corrupt_saved_stack(&verifier_tcb) ||
        !mps2_corrupt_saved_stack(&probe_tcb))
    {
        osr_boot_test_fail();
    }
#endif
#ifdef OSR_FATAL_MPU_TEST
    inject_fatal_mpu_fault();
#endif
#ifdef OSR_TEST_IVT_CRC
    /* Verify the active copy before changing a reserved, non-dispatched word. */
    if (vector_bytes() != sizeof(vector_copy)) { osr_boot_test_fail(); }
    for (size_t i = 0; i < sizeof(vector_copy); ++i)
    {
        ((uint8_t *)vector_copy)[i] = osr_vectors[i];
    }
    *(volatile uint32_t *)0xE000ED08UL = (uint32_t)(uintptr_t)vector_copy;
    __asm__ volatile("dsb\n\tisb" ::: "memory");
    if (vector_copy[7] != 0U ||
        safety_ivt_check(SCB_VTOR, CHECKED_VECTORS, vector_bytes(), vector_crc) != SAFETY_OK)
    {
        osr_boot_test_fail();
    }
    vector_copy[7] = 1U;
    __asm__ volatile("dsb" ::: "memory");
#endif
    if (!mps2_safety_timer_start(2U, monitor_cycle, osr_boot_test_fail))
    {
        osr_boot_test_fail();
    }
#if defined(OSR_TEST_IVT_RESET) && !defined(OSR_TEST_IVT_CRC)
    /* Select the identical reset-vector copy. IRQ8 still dispatches while
     * the safety monitor can observe the unexpected table address. */
    *(volatile uint32_t *)0xE000ED08UL = 0U;
    __asm__ volatile("dsb\n\tisb" ::: "memory");
#endif
#if defined(OSR_TEST_STALL_RESET) || defined(OSR_TEST_CLOCK_DRIFT)
    /* This task never releases BASEPRI or participates in the stop action. */
    for (;;)
    {
        __asm__ volatile("wfi");
    }
#endif
    while (!stop_requested)
    {
        __asm__ volatile("wfi");
    }
    taskEXIT_CRITICAL();

    /* RTOS APIs execute in task context, outside the high-priority ISR. */
    vTaskSuspend(probe_handle);
    if (mps2_output_enabled() || accepted == 0U || rejected_count != SAFETY_MAILBOX_FAILURE_LIMIT ||
        safety_ss_get_level(&monitor.state) != SAFETY_SS_LEVEL2_CONTROLLED_STOP ||
        notified_level != SAFETY_SS_LEVEL2_CONTROLLED_STOP ||
        eTaskGetState(probe_handle) != eSuspended)
    {
        osr_boot_test_fail();
    }
#if defined(OSR_TEST_SAVED_MPU) || defined(OSR_TEST_MPU_CTRL) || defined(OSR_TEST_IVT_RESET) || defined(OSR_TEST_DEVICE_FAULT) || defined(OSR_TEST_STALL_RESET)
    osr_boot_test_fail();
#endif
    finish("Cortex-M4 timer, mailbox and controlled stop passed\n", 0U);
}

#ifdef OSR_TEST_MAILBOX_PROTOCOL
static void check_mailbox_protocol(const safety_ss_ops_t *ops)
{
    safety_mailbox_t frame = { .schema_id = 1U, .data_len = 1U, .data = { 37U } };
    uint8_t sample = 0U;
    volatile safety_mailbox_t *mb = &shared.frame.channel.slot;
    if (safety_channel_init(&monitor, ops, sample_valid) != SAFETY_OK ||
        safety_mailbox_publish(mb, &frame) != SAFETY_OK)
    {
        osr_boot_test_fail();
    }
    mb->timestamp_ms ^= 1U;
    if (safety_channel_cycle(&monitor, 0U, mb, &sample, 1U, NULL) != SAFETY_ERR_CRC_FAIL)
    {
        osr_boot_test_fail();
    }
    mb->timestamp_ms ^= 1U;
    /* Model IRQ entry after the writer invalidates the slot, before commit. */
    mb->committed = 0U;
    if (safety_channel_cycle(&monitor, 0U, mb, &sample, 1U, NULL) != SAFETY_ERR_CRC_FAIL ||
        sample != 0U || safety_mailbox_publish(mb, &frame) != SAFETY_OK ||
        safety_channel_cycle(&monitor, 0U, mb, &sample, 1U, NULL) != SAFETY_OK ||
        sample != 37U)
    {
        osr_boot_test_fail();
    }
    frame.sequence = 2U;
    if (safety_mailbox_publish(mb, &frame) != SAFETY_OK ||
        safety_channel_cycle(&monitor, 0U, mb, &sample, 1U, NULL) != SAFETY_ERR_SEQUENCE)
    {
        osr_boot_test_fail();
    }
    /* Seed the boundary to avoid four billion timer periods. */
    monitor.rx.expected_sequence = UINT32_MAX;
    frame.sequence = UINT32_MAX;
    if (safety_mailbox_publish(mb, &frame) != SAFETY_OK ||
        safety_channel_cycle(&monitor, 0U, mb, &sample, 1U, NULL) != SAFETY_OK)
    {
        osr_boot_test_fail();
    }
    frame.sequence = 0U;
    if (safety_mailbox_publish(mb, &frame) != SAFETY_OK ||
        safety_channel_cycle(&monitor, 0U, mb, &sample, 1U, NULL) != SAFETY_OK ||
        safety_channel_cycle(&monitor, 0U, mb, &sample, 1U, NULL) != SAFETY_ERR_SEQUENCE)
    {
        osr_boot_test_fail();
    }
    finish("Mailbox header, partial publication, gap, wrap and duplicate checks passed\n", 0U);
}
#endif

#ifdef OSR_TEST_ARCH
/* Isolated pre-scheduler image. Exercise the real Arm register backend
 * without installing a second MPU policy on a running FreeRTOS system. */
static void check_arch(const safety_ss_ops_t *state_ops)
{
    if (fault_witness == ARCH_WITNESS)
    {
        fault_witness = 0U;
        finish("MPU readback, repair, HardFault record and Level 3 reset passed\n", 0U);
    }
    const safety_mpu_ops_t *ops = safety_mpu_hw_ops();
    safety_mpu_region_cfg_t regions[SAFETY_MPU_REGION_COUNT] = { 0 };
    safety_mpu_shadow_t shadow;
    const uint32_t code = (SAFETY_MPU_AP_PRIV_RO << SAFETY_MPU_RASR_AP_SHIFT) | SAFETY_MPU_RASR_C;
    const uint32_t data = (SAFETY_MPU_AP_PRIV_RW << SAFETY_MPU_RASR_AP_SHIFT) |
                          SAFETY_MPU_RASR_C | SAFETY_MPU_RASR_XN;
    if ((safety_ss_init(&monitor.state, state_ops) != SAFETY_OK) ||
        (safety_fault_init(&monitor.state) != SAFETY_OK) ||
        (safety_mpu_background_region(&regions[0]) != SAFETY_OK) ||
        (safety_mpu_region_make(0U, 0x40000U, code, &regions[1]) != SAFETY_OK) ||
        (safety_mpu_region_make(0x20000000U, 0x10000U, data, &regions[2]) != SAFETY_OK) ||
        (safety_mpu_shadow_build(&shadow, regions, SAFETY_MPU_CTRL_ENABLE) != SAFETY_OK) ||
        (safety_mpu_init(ops, &shadow) != SAFETY_OK))
    {
        osr_boot_test_fail();
    }
    /* Change only the base of a disabled slot. */
    ops->write_region(ops->ctx, 7U, 0x20000000U, 0U);
    ops->barrier(ops->ctx);
    if ((safety_mpu_integrity_check(ops, &shadow) != SAFETY_ERR_INTEGRITY) ||
        (safety_mpu_integrity_check(ops, &shadow) != SAFETY_OK))
    {
        osr_boot_test_fail();
    }
    __asm__ volatile(".global osr_fault_pc\nosr_fault_pc: udf #0" ::: "memory");
    osr_boot_test_fail();
}
#endif

#ifdef OSR_TEST_HAL_REJECTION
static void unexpected_tick(uint32_t now_ms)
{
    (void)now_ms;
    osr_boot_test_fail();
}

static void priority_fault(void)
{
    if ((*(volatile uint32_t *)0x40000000UL != 0U) || mps2_output_enabled())
    {
        osr_boot_test_fail();
    }
    finish("Invalid HAL settings rejected and priority fault stopped timer\n", 0U);
}

static void check_hal_rejection(void)
{
    const configSTACK_DEPTH_TYPE depth = VERIFIER_DEPTH;
    const MemoryRegion_t regions[portNUM_CONFIGURABLE_REGIONS] = { 0 };
    if (mps2_mpu_register_task(&verifier_tcb, verifier_stack, depth, regions, (TaskHandle_t)5U, 0U, 2U) ||
        mps2_mpu_register_task(&verifier_tcb, verifier_stack, depth, regions, (TaskHandle_t)1U, 5U, 2U) ||
        mps2_mpu_register_task(&verifier_tcb, verifier_stack, depth, regions, NULL, 0U, 2U) ||
        mps2_mpu_register_task(&verifier_tcb, verifier_stack, depth, NULL, NULL, 1U, 2U) ||
        mps2_mpu_register_task(&verifier_tcb, verifier_stack, depth, regions, (TaskHandle_t)1U, 1U, 2U))
    {
        osr_boot_test_fail();
    }
    if (mps2_mpu_fault_count(8U) != 0U ||
        mps2_mpu_register_task(NULL, verifier_stack, depth, NULL, NULL, 0U, 2U) ||
        mps2_mpu_register_task(&verifier_tcb, NULL, depth, NULL, NULL, 0U, 2U) ||
        mps2_mpu_register_task(&verifier_tcb, verifier_stack, 0U, NULL, NULL, 0U, 2U) ||
        !mps2_mpu_register_task(&verifier_tcb, verifier_stack, depth, NULL, NULL, 0U, 2U) ||
        mps2_mpu_register_task(&verifier_tcb, probe_stack, depth, NULL, NULL, 0U, 2U) ||
        mps2_mpu_register_task(&probe_tcb, verifier_stack, depth, NULL, NULL, 0U, 2U))
    {
        osr_boot_test_fail();
    }
    if (mps2_watchdog_start(0U) || mps2_watchdog_start(UINT32_MAX) ||
        !mps2_watchdog_start(1000U) || mps2_watchdog_start(1000U) ||
        mps2_safety_timer_start(0U, unexpected_tick, priority_fault) ||
        mps2_safety_timer_start(UINT32_MAX, unexpected_tick, priority_fault) ||
        mps2_safety_timer_start(10U, NULL, priority_fault) ||
        mps2_safety_timer_start(10U, unexpected_tick, NULL) ||
        !mps2_safety_timer_start(10U, unexpected_tick, priority_fault) ||
        mps2_safety_timer_start(10U, unexpected_tick, priority_fault))
    {
        osr_boot_test_fail();
    }
    *(volatile uint8_t *)0xE000E408UL = 0x80U;
    __asm__ volatile("dsb\n\tisb" ::: "memory");
    for (;;)
    {
        __asm__ volatile("wfi");
    }
}
#endif

#ifdef OSR_ARM_UNIT
int main(void);
#endif
void osr_boot_test_main(void);

void osr_boot_test_main(void)
{
#ifdef OSR_MONITOR_CASES
    osr_monitor_cases();
    osr_boot_test_fail();
#endif
#ifdef OSR_TEST_HAL_REJECTION
    check_hal_rejection();
#endif
#ifdef OSR_ARM_UNIT
    if (main() != 0)
    {
        osr_boot_test_fail();
    }
    finish("ARM unit checks passed\n", 0U);
#endif
#ifdef OSR_KERNEL_CASES
    void *object = osr_kernel_create();
    if (object == NULL)
    {
        osr_boot_test_fail();
    }
#endif
#ifndef OSR_TEST_MPU_SWITCH
#ifdef OSR_KERNEL_CASES
    const uint32_t ipc_id = (uint32_t)object;
#else
    const uint32_t ipc_id = 0U;
#endif
#endif
    const TaskParameters_t probe = {
#ifdef OSR_KERNEL_CASES
        .pvParameters = object,
#endif
        .pvTaskCode = unprivileged_probe,
        .pcName = "probe",
        .usStackDepth = sizeof(probe_stack) / sizeof(probe_stack[0]),
        .uxPriority = 1U,
        .puxStackBuffer = probe_stack,
        .xRegions = {
            { (void *)&shared, sizeof(shared), portMPU_REGION_READ_WRITE
                | portMPU_REGION_EXECUTE_NEVER },
#ifdef OSR_COVERAGE
            { __qm_counters, sizeof(__qm_counters), portMPU_REGION_READ_WRITE
                | portMPU_REGION_EXECUTE_NEVER },
#endif
        },
        .pxTaskBuffer = &probe_tcb
    };

    static const safety_ss_ops_t state_ops = {
        .suspend_qm = request_stop, .app_notify = notify_level, .system_reset = system_reset
    };
#ifdef OSR_TEST_ARCH
    check_arch(&state_ops);
#endif
#ifdef OSR_TEST_MAILBOX_PROTOCOL
    check_mailbox_protocol(&state_ops);
#endif
#ifdef OSR_TEST_IVT_RESET
    if (reset_witness == RESET_WITNESS)
    {
        reset_witness = 0U;
        finish("Vector integrity error entered Level 3 and restarted the Cortex-M4\n", 0U);
    }
#endif
#ifdef OSR_TEST_LATE_WATCHDOG
    if (late_witness == LATE_WITNESS)
    {
        late_witness = 0U;
        finish("Late watchdog checkpoint inhibited output and caused Level 3 restart\n", 0U);
    }
#endif
#ifdef OSR_TEST_CLOCK_DRIFT
    if (clock_witness == CLOCK_WITNESS)
    {
        clock_witness = 0U;
        finish("Clock drift inhibited output and triggered restart on third fault\n", 0U);
    }
#endif
#ifdef OSR_TEST_BROWNOUT
    if (bod_phase != 0U)
    {
        const safety_bod_store_t store = { .slots = 1U, .read = bod_read, .write = bod_write };
        if (safety_bod_recover(&bod_event, &bod_history, &store) != SAFETY_OK ||
            bod_phase != 2U || bod_words[0] != 1234U || bod_words[1] != SAFETY_RESET_BROWNOUT ||
            bod_words[2] != 1U || bod_history.consecutive != 1U || bod_event.marker != 0U)
        {
            osr_boot_test_fail();
        }
        finish("BOD inhibited output; interrupted boot log recovered after second reset\n", 0U);
    }
    (void)safety_boot_check_reset_cause(&bod_history, SAFETY_RESET_POWER_ON);
    for (uint32_t i = 0U; i < SAFETY_BOD_SLOT_WORDS; i++)
    {
        bod_words[i] = SAFETY_BOD_EMPTY;
    }
#endif
#ifdef OSR_TEST_MPU_CTRL
    if (ctrl_witness == CTRL_WITNESS)
    {
        ctrl_witness = 0U;
        finish("MPU control mismatch inhibited output and restarted the CPU\n", 0U);
    }
#endif
#ifdef OSR_TEST_SAVED_MPU
    if (saved_map_witness == SAVED_MAP_WITNESS)
    {
        saved_map_witness = 0U;
        finish("Saved MPU context corruption caused Level 3 restart\n", 0U);
    }
#endif
#ifdef OSR_FATAL_MPU_TEST
    if (fatal_witness == MPU_FATAL_WITNESS)
    {
        fatal_witness = 0U;
        finish("Fatal MPU fault inhibited output and reset on first IRQ8 pass\n", 0U);
    }
#endif
#ifdef OSR_TEST_ACL_UPDATE
    if (acl_update_witness == ACL_UPDATE_WITNESS)
    {
        acl_update_witness = 0U;
        finish("ACL update failure inhibited output and caused Level 3 restart\n", 0U);
    }
#endif
    static const safety_wdg_ops_t watchdog_ops = { .hw_kick = mps2_watchdog_kick };
#ifdef OSR_TEST_STALL_RESET
    if (stall_witness == STALL_WITNESS)
    {
        stall_witness = 0U;
        finish("Scheduler stall inhibited output; watchdog NMI and second-stage reset passed\n", 0U);
    }
#endif
#ifdef OSR_TEST_DEVICE_FAULT
    if (device_witness == DEVICE_WITNESS)
    {
        device_witness = 0U;
        finish("QM timer read denied by MPU; Level 3 reset passed\n", 0U);
    }
#endif
    mps2_output_set_enabled(false);
    if (!mps2_watchdog_start(SAFETY_WDG_TIMEOUT_MS) ||
        safety_wdg_init(&watchdog, &watchdog_ops, CHECK_VECTOR | CHECK_CHANNEL_RESPONSE | CHECK_PERIPHERAL_MPU) != SAFETY_OK)
    {
        osr_boot_test_fail();
    }
#ifdef OSR_TEST_RESET_HISTORY
    safety_reset_cause_t cause = SAFETY_RESET_POWER_ON;
    if (level3_reset == 1U)
    {
        cause = SAFETY_RESET_SOFTWARE;
    }
    else if (timeout_count != 0U)
    {
        cause = SAFETY_RESET_WATCHDOG;
    }
    const safety_ss_level_t level = safety_boot_check_reset_cause(&history, cause);
    if (history.consecutive != timeout_count || timeout_count > 3U ||
        safety_ss_init(&monitor.state, &state_ops) != SAFETY_OK)
    {
        osr_boot_test_fail();
    }
    if (level3_reset == 1U && timeout_count == 3U &&
        level == SAFETY_SS_LEVEL3_EMERGENCY_RESET && !mps2_output_enabled())
    {
        finish("Three watchdog resets escalated to Level 3; warm restart preserved latch\n", 0U);
    }
    if (timeout_count > 0U)
    {
        const safety_ss_level_t expected = timeout_count == 3U ?
            SAFETY_SS_LEVEL3_EMERGENCY_RESET : SAFETY_SS_LEVEL2_CONTROLLED_STOP;
        if (level != expected || safety_ss_enter(&monitor.state, level) != SAFETY_OK ||
            !stop_requested || mps2_output_enabled() || timeout_count == 3U)
        {
            osr_boot_test_fail();
        }
    }
    else if (level != SAFETY_SS_LEVEL0_NORMAL)
    {
        osr_boot_test_fail();
    }
    for (;;)
    {
        __asm__ volatile("wfi");
    }
#endif
#ifdef OSR_TEST_UNKNOWN_TCB
    static StaticTask_t uncreated;
    const StaticTask_t *verifier_storage = &uncreated;
#else
    const StaticTask_t *verifier_storage = &verifier_tcb;
#endif
    vector_crc = safety_crc32(osr_vectors, vector_bytes());
    if (SCB_VTOR != (uintptr_t)osr_vectors ||
        safety_channel_open(&monitor, &sample_channel, &state_ops, sample_valid) != SAFETY_OK ||
        initialized_word != INITIALIZED_WORD || shared.frame.progress != 0U
#ifndef OSR_TEST_MPU_SWITCH
        || xTaskCreateRestrictedStatic(&probe, &probe_handle) != pdPASS
        || !mps2_mpu_register_task(&probe_tcb, probe_stack, probe.usStackDepth, probe.xRegions,
                                   probe_handle, ipc_id, probe.uxPriority)
#endif
        || xTaskCreateStatic(verify_scheduler, "verify", VERIFIER_DEPTH,
#ifdef OSR_KERNEL_CASES
                             object,
#else
                             NULL,
#endif
                             2U | portPRIVILEGE_BIT, verifier_stack, &verifier_tcb) == NULL
        || !mps2_mpu_register_task(verifier_storage, verifier_stack, VERIFIER_DEPTH, NULL, NULL, 0U, 2U))
    {
        osr_boot_test_fail();
    }

#ifdef OSR_TEST_MPU_SWITCH
    (void)probe;
    osr_switch_create();
#endif
#ifdef OSR_KERNEL_CASES
    osr_kernel_create_witness();
#endif
    vTaskStartScheduler();
    osr_boot_test_fail();
}
