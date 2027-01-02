/* SPDX-License-Identifier: Apache-2.0 */
/* One isolated port assertion per boot. An unexpected exception or a
 * normal return from the selected API must never count as a pass. */
#include "FreeRTOS.h"
#include "task.h"

int main(void);
void osr_vendor_pass(void) __attribute__((noreturn));
void osr_vendor_irq(void);
void __wrap_osr_boot_test_fail(void) __attribute__((noreturn));
void __real_osr_boot_test_fail(void) __attribute__((noreturn));
static volatile BaseType_t armed;

void __wrap_osr_boot_test_fail(void)
{
    uint32_t ipsr;
    __asm__ volatile("mrs %0, ipsr" : "=r"(ipsr));
    if (armed && ipsr == (OSR_PORT_GUARD == 3 ? 25U : 0U))
    {
        armed = pdFALSE;
        osr_vendor_pass();
    }
    __real_osr_boot_test_fail();
}

void osr_vendor_irq(void)
{
#if OSR_PORT_GUARD == 3
    armed = pdTRUE;
    vPortValidateInterruptPriority();
#endif
    __real_osr_boot_test_fail();
}

static void probe(void *arg)
{
    (void)arg;
    vPortValidateInterruptPriority();
    taskENTER_CRITICAL();
    taskEXIT_CRITICAL();
#if OSR_PORT_GUARD == 1
    armed = pdTRUE;
    vPortExitCritical();
#elif OSR_PORT_GUARD == 2
    armed = pdTRUE;
    vPortEndScheduler();
#elif OSR_PORT_GUARD == 3
    *(volatile uint8_t *)0xe000e409UL = 0;
    *(volatile uint32_t *)0xe000e100UL = 1U << 9;
    *(volatile uint32_t *)0xe000e200UL = 1U << 9;
    __asm__ volatile("dsb\n isb" ::: "memory");
#elif OSR_PORT_GUARD == 4
    /* AIRCR.VECTKEY and PRIGROUP=7, confined to this test image. */
    *(volatile uint32_t *)0xe000ed0cUL = 0x05fa0700UL;
    __asm__ volatile("dsb\n isb" ::: "memory");
    if ((*(volatile uint32_t *)0xe000ed0cUL & 0x700U) != 0x700U) { __real_osr_boot_test_fail(); }
    armed = pdTRUE;
    vPortValidateInterruptPriority();
#elif OSR_PORT_GUARD == 5 || OSR_PORT_GUARD == 6
    armed = pdFALSE; /* The scheduler should have rejected the vector table. */
#else
#error "Unknown port assertion"
#endif
    __real_osr_boot_test_fail();
}

int main(void)
{
    static StaticTask_t task;
    static StackType_t stack[512] __attribute__((aligned(2048)));
    if (!xTaskCreateStatic(probe, "guard", 512, NULL, portPRIVILEGE_BIT | 1U, stack, &task)) { return 1; }
#if OSR_PORT_GUARD == 5 || OSR_PORT_GUARD == 6
    armed = pdTRUE;
#endif
    vTaskStartScheduler();
    return 1;
}
