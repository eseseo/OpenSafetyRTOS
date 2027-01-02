/* SPDX-License-Identifier: Apache-2.0 */
/* Rejected synthetic basic frames must leave PSP and the saved stack intact. */
#define MPU_WRAPPERS_INCLUDED_FROM_API_FILE
#include "FreeRTOS.h"
#include "task.h"
#include "mpu_syscall_numbers.h"

int main(void);
void osr_vendor_pass(void) __attribute__((noreturn));
void osr_vendor_irq(void);
void vSystemCallEnter(uint32_t *, uint32_t, uint8_t);
void vSystemCallExit(uint32_t *, uint32_t);
extern uint32_t __syscalls_flash_start__[], __syscalls_flash_end__[], __privileged_functions_end__[];
extern UBaseType_t uxSystemCallImplementations[NUM_SYSTEM_CALLS];
#define CHECK(x) do { if (!(x)) { osr_boot_test_fail(); } } while (0)
void osr_vendor_irq(void) { osr_boot_test_fail(); }

static void probe(void *arg)
{
    (void)arg;
    taskENTER_CRITICAL();
    xMPU_SETTINGS *m = xTaskGetMPUSettings(NULL);
    uint32_t frame[8] = {0};
    uint32_t **saved = &m->xSystemCallStackInfo.pulTaskStack;
    uint8_t on = 0, off = 0;
    while (on < NUM_SYSTEM_CALLS && !uxSystemCallImplementations[on]) { ++on; }
    while (off < NUM_SYSTEM_CALLS && uxSystemCallImplementations[off]) { ++off; }
    CHECK(on < NUM_SYSTEM_CALLS && off < NUM_SYSTEM_CALLS && !*saved);
    const uint32_t start = (uint32_t)__syscalls_flash_start__;
    uint32_t before, after;
    __asm__ volatile("mrs %0, psp" : "=r"(before));
    frame[6] = start - 2U;
    vSystemCallEnter(frame, 0xfffffffdU, on);
    CHECK(!*saved);
    frame[6] = (uint32_t)__syscalls_flash_end__ + 2U;
    vSystemCallEnter(frame, 0xfffffffdU, on);
    CHECK(!*saved);
    frame[6] = start;
    *saved = frame;
    vSystemCallEnter(frame, 0xfffffffdU, on);
    CHECK(*saved == frame);
    *saved = NULL;
    vSystemCallEnter(frame, 0xfffffffdU, off);
    CHECK(!*saved);
    frame[6] = 2;
    vSystemCallExit(frame, 0xfffffffdU);
    frame[6] = (uint32_t)__privileged_functions_end__ + 2U;
    vSystemCallExit(frame, 0xfffffffdU);
    __asm__ volatile("mrs %0, psp" : "=r"(after));
    CHECK(!*saved && before == after && xIsPrivileged());
    taskEXIT_CRITICAL();
    __asm__ volatile("svc 255" ::: "memory");
    CHECK(xIsPrivileged());
    taskENTER_CRITICAL();
    /* Only change the software access descriptor in this isolated task. */
    m->ulTaskFlags &= ~portTASK_IS_PRIVILEGED_FLAG;
    for (unsigned i = 0; i < portTOTAL_NUM_REGIONS_IN_TCB; ++i)
    {
        m->xRegionSettings[i].ulRegionStartAddress = 0x20001000U;
        m->xRegionSettings[i].ulRegionEndAddress = 0x200010ffU;
        m->xRegionSettings[i].ulRegionPermissions = tskMPU_READ_PERMISSION;
    }
    const void *base = (const void *)0x20001000U;
    CHECK(xPortIsAuthorizedToAccessBuffer(base, 256, tskMPU_READ_PERMISSION) == pdTRUE);
    CHECK(!xPortIsAuthorizedToAccessBuffer(base, 257, tskMPU_READ_PERMISSION));
    CHECK(!xPortIsAuthorizedToAccessBuffer(base, 1, tskMPU_WRITE_PERMISSION));
    CHECK(!xPortIsAuthorizedToAccessBuffer((void *)0x20000fffU, 2, tskMPU_READ_PERMISSION));
    CHECK(!xPortIsAuthorizedToAccessBuffer((void *)UINT32_MAX, 2, tskMPU_READ_PERMISSION));
    m->ulTaskFlags |= portTASK_IS_PRIVILEGED_FLAG;
    taskEXIT_CRITICAL();
    for (unsigned i = 0; i < 1000; ++i) { vPortEnterCritical(); }
    vPortEndScheduler();
    for (unsigned i = 0; i < 1000; ++i) { vPortExitCritical(); }
    osr_vendor_pass();
}

int main(void)
{
    static xMPU_SETTINGS dummy;
    static StaticTask_t task;
    static StackType_t stack[512] __attribute__((aligned(2048)));
    const MemoryRegion_t regions[portNUM_CONFIGURABLE_REGIONS] = {{NULL, UINT32_MAX, 0}};
    vPortStoreTaskMPUSettings(&dummy, regions, NULL, 0);
    CHECK((dummy.xRegion[1].ulRegionAttribute & 63U) == 63U);
    CHECK(xTaskCreateStatic(probe, "bounds", 512, NULL, portPRIVILEGE_BIT | 1U, stack, &task));
    vTaskStartScheduler();
    return 1;
}
