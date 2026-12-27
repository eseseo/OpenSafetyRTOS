/* SPDX-License-Identifier: Apache-2.0 */
/* Each case boots in a private image. No scheduler or production task runs. */
#include "monitor_cases.h"
#include "mpu_monitor.h"
#include "safety_io.h"
#include "safety/channel_monitor.h"

#define REG(addr) (*(volatile uint32_t *)(addr))
#define CTRL REG(0xE000ED94UL)
#define RNR REG(0xE000ED98UL)
#define RBAR REG(0xE000ED9CUL)
#define RASR REG(0xE000EDA0UL)
#define SYNC() __asm__ volatile("dsb\n\tisb" ::: "memory")
#define REQUIRE(x) do { if (!(x)) { osr_boot_test_fail(); } } while (0)

#if defined(OSR_TEST_MPU_MATRIX) || defined(OSR_GUARD_SEALED) || defined(OSR_GUARD_FULL)
static StaticTask_t storage;
static StackType_t stack[128] __attribute__((aligned(512)));

static void never_run(void *arg)
{
    (void)arg;
    osr_boot_test_fail();
}

static void create_task(void)
{
    REQUIRE(xTaskCreateStatic(never_run, "bound", 128U, NULL, 1U | portPRIVILEGE_BIT,
                              stack, &storage) != NULL);
    REQUIRE(mps2_mpu_register_task(&storage, stack, 128U, NULL, NULL, 0U, 1U));
    /* Privileged background mapping only in this pre-scheduler test. */
    CTRL = 5U;
    SYNC();
}
#endif

#ifdef OSR_TEST_CREATION_GUARD
static volatile bool armed;
void __wrap_osr_boot_test_fail(void) __attribute__((noreturn));
void __real_osr_boot_test_fail(void) __attribute__((noreturn));
void __wrap_osr_boot_test_fail(void)
{
    if (!armed)
    {
        __real_osr_boot_test_fail();
    }
    osr_case_pass();
}

void osr_monitor_cases(void)
{
#ifdef OSR_GUARD_NULL
    TaskHandle_t handle = NULL;
#else
    extern TaskHandle_t volatile pxCurrentTCB;
    create_task();
    TaskHandle_t handle = pxCurrentTCB;
    REQUIRE(handle != NULL);
#ifdef OSR_GUARD_FULL
    /* Replay the notification until the bounded trace buffer fills. */
    for (unsigned i = 1U; i < configPROTECTED_KERNEL_OBJECT_POOL_SIZE; ++i)
    {
        mps2_task_created(handle, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    }
#else
    REQUIRE(mps2_mpu_monitor_init());
#endif
#endif
    armed = true;
    mps2_task_created(handle, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    armed = false;
    __real_osr_boot_test_fail();
}
#endif

#ifdef OSR_TEST_WDG_READBACK
#define WDG_LOAD REG(0x40008000UL)
#define WDG_CTRL REG(0x40008008UL)
#define WDG_LOCK REG(0x40008C00UL)
#define UNLOCK 0x1ACCE551UL
static unsigned fault;

void osr_wdg_after_lock(void)
{
    REQUIRE(WDG_CTRL == 3U && WDG_LOAD == 12499999U && WDG_LOCK == 1U);
    WDG_LOCK = UNLOCK;
    switch (fault)
    {
        case 0U: WDG_CTRL = 1U; break;
        case 1U: WDG_LOAD = 12499998U; break;
        case 2U: return; /* Leave the correct configuration unlocked. */
        default: break;
    }
    WDG_LOCK = 1U;
    SYNC();
}

void osr_monitor_cases(void)
{
    mps2_output_set_enabled(false);
    for (fault = 0U; fault < 4U; ++fault)
    {
        REQUIRE(mps2_watchdog_start(1000U) == (fault == 3U));
        REQUIRE(WDG_CTRL == ((fault == 0U) ? 1U : 3U));
        REQUIRE(WDG_LOAD == ((fault == 1U) ? 12499998U : 12499999U));
        REQUIRE(WDG_LOCK == ((fault == 2U) ? 0U : 1U));
        REQUIRE(!mps2_output_enabled());
        WDG_LOCK = UNLOCK;
        WDG_CTRL = 0U;
        WDG_LOCK = 1U;
        SYNC();
    }
    osr_case_pass();
}
#endif

#ifdef OSR_TEST_PUBLISH_FAILURE
static unsigned publishes;
safety_status_t __wrap_safety_mailbox_publish(volatile safety_mailbox_t *mb,
                                              const safety_mailbox_t *frame);
safety_status_t __wrap_safety_mailbox_publish(volatile safety_mailbox_t *mb,
                                              const safety_mailbox_t *frame)
{
    REQUIRE(mb != NULL && frame->sequence == 17U && frame->data[0] == 42U);
    publishes++;
    return SAFETY_ERR_STATE;
}

static uint32_t sample_time(void) { return 2U; }

void osr_monitor_cases(void)
{
    safety_channel_storage_t slot = { .next_sequence = 17U };
    const safety_channel_config_t cfg = { .storage = &slot, .sender_ms = sample_time,
                                          .failure_limit = 1U };
    const uint8_t value = 42U;
    REQUIRE(safety_channel_send(&cfg, &value, 1U) == SAFETY_ERR_STATE);
    REQUIRE(publishes == 1U && slot.next_sequence == 17U && slot.slot.committed == 0U);
    osr_case_pass();
}
#endif

#ifdef OSR_TEST_NULL_FRAME
#include "arch/fault.h"
static safety_ss_t state;
extern void HardFault_Handler(void);
static void observe_reset(void *ctx)
{
    (void)ctx;
    const safety_fault_record_t *record = safety_fault_get_record();
    REQUIRE(record->magic == SAFETY_FAULT_RECORD_MAGIC && record->stacked_pc == 0U &&
            record->stacked_lr == 0U && state.level == SAFETY_SS_LEVEL3_EMERGENCY_RESET);
    osr_case_pass();
}

void osr_monitor_cases(void)
{
    const safety_ss_ops_t ops = { .system_reset = observe_reset };
    REQUIRE(safety_ss_init(&state, &ops) == SAFETY_OK);
    REQUIRE(safety_fault_init(&state) == SAFETY_OK);
    /* Synthetic PSP selector, not a hardware exception. Keep MSP as C stack. */
    __asm__ volatile("movs r0, #0\n\tmsr psp, r0\n\tmovs r0, #4\n\tmov lr, r0\n\t"
                     "b HardFault_Handler" ::: "r0", "lr", "memory");
    __builtin_unreachable();
}
#endif

#ifdef OSR_TEST_MPU_MATRIX
static safety_ss_t state;
static volatile uint32_t resets;
static volatile bool pendsv_done;
static unsigned stuck;
static bool injecting;
static unsigned samples;
static unsigned writes;

static void observe_reset(void *ctx)
{
    (void)ctx;
    REQUIRE(state.level == SAFETY_SS_LEVEL3_EMERGENCY_RESET);
    resets++;
}
static const safety_ss_ops_t ops = { .system_reset = observe_reset };
static void clear_state(void)
{
    resets = 0U;
    REQUIRE(safety_ss_init(&state, &ops) == SAFETY_OK);
}

void osr_test_pendsv(void)
{
    REQUIRE((REG(0xE000ED24UL) & (1UL << 10U)) != 0U);
    osr_toggle_priority();
    REQUIRE(mps2_mpu_monitor_check(&state, 96U) == SAFETY_ERR_STATE && resets == 1U);
    osr_toggle_priority();
    clear_state();
    xMPU_SETTINGS *settings = xTaskGetMPUSettings(NULL);
    settings->ulAccessControlList[0] ^= 1U;
    REQUIRE(mps2_mpu_monitor_check(&state, 98U) == SAFETY_ERR_STATE && resets == 1U);
    settings->ulAccessControlList[0] ^= 1U;
    clear_state();
    REQUIRE(mps2_mpu_monitor_check(&state, 100U) == SAFETY_ERR_MPU_TRANSITION);
    REQUIRE(resets == 0U && state.level == SAFETY_SS_LEVEL0_NORMAL);
    REQUIRE(mps2_mpu_monitor_check(&state, 102U) == SAFETY_ERR_STATE);
    REQUIRE(resets == 1U);
    pendsv_done = true;
}

/* Slot 7 stays disabled. RBAR and XN can be faulted without remapping code. */
void osr_mpu_after_write(uint32_t slot)
{
    REQUIRE(slot == 7U && RNR == 7U && (RBAR & ~31UL) == 0U && RASR == 0U);
    writes++;
    if (stuck == 1U)
    {
        RBAR = 0x20000000U;
    }
    else if (stuck == 2U)
    {
        RASR = portMPU_REGION_EXECUTE_NEVER;
    }
    SYNC();
}

#ifndef OSR_TEST_MATRIX_HOOK
void osr_before_mpu_read(void)
{
    if (injecting && RNR == 7U && ++samples == 2U)
    {
        osr_mpu_after_write(7U);
    }
}
#endif

static void check_repair(unsigned fault, uint32_t count, safety_ss_level_t level)
{
    stuck = fault;
    writes = 0U;
    samples = 0U;
    RNR = 7U;
    RBAR = 0x20000000U;
    RASR = 0U;
    RNR = 5U;
    SYNC();
    injecting = true;
    const safety_status_t status = mps2_mpu_monitor_check(&state, count);
    injecting = false;
    REQUIRE(status == ((fault == 0U) ? SAFETY_ERR_INTEGRITY : SAFETY_ERR_STATE));
    REQUIRE(RNR == 5U && writes == 1U && state.level == level);
    REQUIRE(mps2_mpu_fault_count(7U) == count);
    REQUIRE(resets == ((fault == 0U) ? 0U : 1U));
    RNR = 7U;
    REQUIRE((RBAR & ~31UL) == ((fault == 1U) ? 0x20000000U : 0U));
    REQUIRE(RASR == ((fault == 2U) ? portMPU_REGION_EXECUTE_NEVER : 0U));
    RBAR = 0U;
    RASR = 0U;
    SYNC();
}

static void sample_psp(uintptr_t address, bool valid)
{
    clear_state();
    __asm__ volatile("msr psp, %0\n\tisb" : : "r"(address) : "memory");
    const safety_status_t status = mps2_mpu_monitor_check(&state, 0U);
    REQUIRE(status == (valid ? SAFETY_OK : SAFETY_ERR_STATE));
    REQUIRE(resets == (valid ? 0U : 1U));
}

void osr_monitor_cases(void)
{
    osr_set_mpu_type(REG(0xE000ED90UL));
    clear_state();
    REQUIRE(mps2_mpu_monitor_check(&state, 0U) == SAFETY_ERR_STATE && resets == 1U);
    clear_state();
    REQUIRE(!mps2_acl_set(&state, NULL, true) && resets == 1U);
    clear_state();
    REQUIRE(!mps2_mpu_monitor_init()); /* MPU disabled */
    CTRL = 5U;
    SYNC();
    REQUIRE(!mps2_mpu_monitor_init()); /* empty */
    REQUIRE(!mps2_mpu_register_task(&storage, (StackType_t *)0xffffffe0UL, 16U, NULL, NULL, 0U, 1U));
    REQUIRE(!mps2_mpu_register_task(&storage, stack, 128U, NULL, NULL, 0U, configMAX_PRIORITIES));
    const uint32_t limit = configPROTECTED_KERNEL_OBJECT_POOL_SIZE;
    osr_set_registration_counts(limit, limit);
    REQUIRE(!mps2_mpu_register_task(&storage, stack, 128U, NULL, NULL, 0U, 1U));
    osr_set_registration_counts(limit + 1U, limit + 1U);
    REQUIRE(!mps2_mpu_monitor_init());
    osr_set_registration_counts(0U, 0U);
    create_task();
    osr_set_mpu_type(7U << 8U);
    REQUIRE(!mps2_mpu_monitor_init());
    osr_set_mpu_type(REG(0xE000ED90UL));
    osr_set_registration_counts(1U, 0U);
    REQUIRE(!mps2_mpu_monitor_init());
    osr_set_registration_counts(1U, 1U);
    osr_toggle_priority();
    REQUIRE(!mps2_mpu_monitor_init());
    osr_toggle_priority();
    osr_toggle_bitmap();
    REQUIRE(!mps2_mpu_monitor_init());
    osr_toggle_bitmap();
    xMPU_SETTINGS *settings = xTaskGetMPUSettings(NULL);
    settings->ulAccessControlList[0] ^= 1U;
    REQUIRE(!mps2_mpu_monitor_init());
    settings->ulAccessControlList[0] ^= 1U;
    settings->ulTaskFlags ^= portTASK_IS_PRIVILEGED_FLAG;
    REQUIRE(!mps2_mpu_monitor_init());
    settings->ulTaskFlags ^= portTASK_IS_PRIVILEGED_FLAG;
    settings->xRegion[0].ulRegionBaseAddress ^= 0x200U;
    REQUIRE(!mps2_mpu_monitor_init());
    settings->xRegion[0].ulRegionBaseAddress ^= 0x200U;
    for (unsigned i = 0U; i < 4U; i++)
    {
        RBAR = settings->xRegion[i].ulRegionBaseAddress;
        RASR = settings->xRegion[i].ulRegionAttribute;
    }
    SYNC();
    REQUIRE(mps2_mpu_monitor_init());
    REQUIRE(!mps2_mpu_monitor_init());
    REQUIRE(!mps2_mpu_register_task(&storage, stack, 128U, NULL, NULL, 0U, 1U));
    const uintptr_t base = (uintptr_t)stack;
    const uintptr_t sys = (uintptr_t)settings->xSystemCallStackInfo.ulSystemCallStackBuffer;
    const uintptr_t end = sys + sizeof(settings->xSystemCallStackInfo.ulSystemCallStackBuffer);
    /* Model an IRQ8 sample after unlink and before pending PendSV runs. */
    __asm__ volatile("cpsid i" ::: "memory");
    osr_toggle_bitmap();
    REG(0xE000ED04UL) = 1UL << 28U;
    SYNC();
    REQUIRE(mps2_mpu_monitor_check(&state, 0U) == SAFETY_ERR_MPU_TRANSITION);
    REG(0xE000ED04UL) = 1UL << 27U;
    osr_toggle_bitmap();
    SYNC();
    __asm__ volatile("cpsie i" ::: "memory");
    sample_psp(base, true);
    sample_psp(base - 4U, false);
    sample_psp(base, true);
    sample_psp(base + sizeof(stack) - 4U, true);
    sample_psp(base + sizeof(stack), false);
    sample_psp(sys - 4U, false);
    sample_psp(sys, true);
    sample_psp(end - 4U, true);
    sample_psp(end, false);
    sample_psp(base, true);
    REG(0xE000ED04UL) = 1UL << 28U;
    SYNC();
    REQUIRE(pendsv_done);
    clear_state();
    check_repair(0U, 1U, SAFETY_SS_LEVEL1_DEGRADED);
    check_repair(0U, 2U, SAFETY_SS_LEVEL1_DEGRADED);
    check_repair(0U, 3U, SAFETY_SS_LEVEL2_CONTROLLED_STOP);
    check_repair(0U, 3U, SAFETY_SS_LEVEL2_CONTROLLED_STOP);
    check_repair(1U, 3U, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
    clear_state();
    check_repair(2U, 3U, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
    osr_case_pass();
}
#endif
