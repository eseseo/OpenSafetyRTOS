/* SPDX-License-Identifier: Apache-2.0 */
/* AN386 extended exception frames and ARM_CM4_MPU privilege transitions. */
#include "FreeRTOS.h"
#include "task.h"

int main(void);
void osr_vendor_pass(void) __attribute__((noreturn));
void osr_vendor_irq(void);
#define CHECK(x) do { if (!(x)) { osr_boot_test_fail(); } } while (0)

static volatile uint32_t progress[8] __attribute__((aligned(32)));
static volatile uint32_t irq_seen;

void osr_vendor_irq(void)
{
    uint32_t ipsr;
    __asm__ volatile("mrs %0, ipsr" : "=r"(ipsr));
    CHECK(ipsr == 25U && xIsPrivileged());
    vPortValidateInterruptPriority();
    irq_seen++;
}

/* Keep all FP registers live over the yield, with no intervening C call.
 * The ABI allows a C callee to overwrite the low FP registers. */
static void exchange(uint32_t id)
{
    uint32_t sent[32], received[32];
    for (uint32_t i = 0; i < 32; ++i)
    {
        sent[i] = 0x3f000000U | (id << 20U) | (progress[id] << 8U) | i;
    }
    __asm__ volatile(
        "vldmia %0, {s0-s31}\n"
        "svc %2\n"
        "vstmia %1, {s0-s31}"
        :: "r"(sent), "r"(received), "I"(portSVC_YIELD)
        : "s0","s1","s2","s3","s4","s5","s6","s7","s8","s9","s10","s11","s12","s13","s14","s15",
          "s16","s17","s18","s19","s20","s21","s22","s23","s24","s25","s26","s27","s28","s29","s30","s31","memory");
    for (uint32_t i = 0; i < 32; ++i)
    {
        CHECK(received[i] == sent[i]);
    }
    ++progress[id];
}

static void worker(void *arg)
{
    (void)arg;
    CHECK(xIsPrivileged());
    vPortSwitchToUserMode();
    __asm__ volatile("isb" ::: "memory");
    CHECK(!xIsPrivileged());
    for (;;)
    {
        exchange(1);
        /* Exercise the 26-word system call frame after first FP use. */
        (void)xTaskGetTickCount();
        CHECK(!xIsPrivileged());
        progress[2] = progress[1];
    }
}

static void driver(void *arg)
{
    (void)arg;
    CHECK(xIsPrivileged());
    vPortValidateInterruptPriority();
    *(volatile uint8_t *)0xe000e409UL = 0xa0;
    *(volatile uint32_t *)0xe000e100UL = 1U << 9;
    *(volatile uint32_t *)0xe000e200UL = 1U << 9;
    __asm__ volatile("dsb\n isb" ::: "memory");
    CHECK(irq_seen == 1);
    while (progress[0] < 8 || progress[2] < 8)
    {
        exchange(0);
        CHECK(xIsPrivileged() && progress[0] < 64);
    }
    osr_vendor_pass();
}

int main(void)
{
    static StaticTask_t tcbs[2];
    static StackType_t stacks[2][512] __attribute__((aligned(2048)));
    const TaskParameters_t desc = {
        .pvTaskCode = worker, .pcName = "fpuser", .usStackDepth = 512,
        .uxPriority = portPRIVILEGE_BIT | 1U, .puxStackBuffer = stacks[1],
        .xRegions = { { (void *)progress, sizeof(progress), portMPU_REGION_READ_WRITE | portMPU_REGION_EXECUTE_NEVER } },
        .pxTaskBuffer = &tcbs[1]
    };
    CHECK(xTaskCreateRestrictedStatic(&desc, NULL) == pdPASS);
    CHECK(xTaskCreateStatic(driver, "fpcheck", 512, NULL, portPRIVILEGE_BIT | 1U, stacks[0], &tcbs[0]));
    /* Pre-start access policy and zero-depth reconfiguration. Do not
     * program the running MPU with this synthetic descriptor table. */
    static xMPU_SETTINGS scratch;
    static uint32_t data[3][8] __attribute__((aligned(32)));
    const MemoryRegion_t regions[3] = {
        { data[0], 32, portMPU_REGION_READ_ONLY },
        { data[1], 32, portMPU_REGION_PRIVILEGED_READ_WRITE_UNPRIV_READ_ONLY },
        { data[2], 32, portMPU_REGION_PRIVILEGED_READ_WRITE }
    };
    CHECK(xPortIsAuthorizedToAccessBuffer(data, sizeof(data), tskMPU_WRITE_PERMISSION));
    CHECK(xPortIsAuthorizedToAccessKernelObject(0));
    vPortStoreTaskMPUSettings(&scratch, regions, stacks[0], 512);
    const uint32_t stack_attr = scratch.xRegion[0].ulRegionAttribute;
    vPortStoreTaskMPUSettings(&scratch, regions, NULL, 0);
    CHECK(stack_attr && scratch.xRegion[0].ulRegionAttribute == stack_attr);
    CHECK(scratch.xRegionSettings[1].ulRegionPermissions == tskMPU_READ_PERMISSION);
    CHECK(scratch.xRegionSettings[2].ulRegionPermissions == tskMPU_READ_PERMISSION);
    CHECK(scratch.xRegionSettings[3].ulRegionPermissions == 0);
    vTaskStartScheduler();
    return 1;
}
