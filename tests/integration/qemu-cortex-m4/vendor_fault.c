/* SPDX-License-Identifier: Apache-2.0 */
/* One damaged operand per QEMU boot. Never run a task after a lost handle. */
#define MPU_WRAPPERS_INCLUDED_FROM_API_FILE
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "event_groups.h"
#include "timers.h"
#include "stream_buffer.h"
#include "mpu_prototypes.h"

int main(void);
void osr_vendor_pass(void) __attribute__((noreturn));
void osr_vendor_irq(void);
void __wrap_osr_boot_test_fail(void) __attribute__((noreturn));
void __real_osr_boot_test_fail(void) __attribute__((noreturn));
volatile unsigned fault_case;
static volatile BaseType_t armed;
#define CHECK(x) do { if (!(x)) { __real_osr_boot_test_fail(); } } while (0)

void __wrap_osr_boot_test_fail(void)
{
    CHECK(armed);
    armed = pdFALSE;
    osr_vendor_pass();
}

void osr_vendor_irq(void) { __real_osr_boot_test_fail(); }
static void unexpected(void *arg) { (void)arg; __real_osr_boot_test_fail(); }

int main(void)
{
    static StaticTask_t tcb;
    static StackType_t stack[256] __attribute__((aligned(1024)));
    static StaticEventGroup_t group, replacement;
    static StaticQueue_t queue;
    static uint8_t byte;
    const TaskParameters_t params = { .pvTaskCode = unexpected, .usStackDepth = 256,
        .uxPriority = portPRIVILEGE_BIT | 1U, .puxStackBuffer = stack, .pxTaskBuffer = &tcb };
    TaskHandle_t handle = NULL;
    const unsigned id = fault_case;
    switch (id)
    {
    case 101:
    case 323:
        armed = pdTRUE;
        (void)MPU_xEventGroupCreateStatic(&group);
        break;
    case 406:
        armed = pdTRUE;
        (void)xQueueCreateStatic(1, 1, &byte, &queue);
        break;
    case 1285:
        armed = pdTRUE;
        (void)xTaskCreateStatic(unexpected, "bad", 256, NULL, 1, stack, &tcb);
        break;
    case 285:
    case 335:
        CHECK(MPU_xEventGroupCreateStatic(&group) == (EventGroupHandle_t)1);
        armed = pdTRUE;
        MPU_vEventGroupDelete((EventGroupHandle_t)1);
        break;
    case 302:
    case 307:
    case 699:
    case 3369:
        handle = MPU_xTaskCreateStatic(unexpected, "task", 256, NULL, params.uxPriority, stack, &tcb);
        CHECK(handle == (TaskHandle_t)1);
        if (id == 3369)
        {
            armed = pdTRUE;
            (void)xTaskResumeFromISR((TaskHandle_t)&tcb);
        }
        else if (id == 699)
        {
            MPU_vTaskSuspend(handle);
            CHECK(eTaskGetState((TaskHandle_t)&tcb) == eRunning);
            osr_vendor_pass();
        }
        else
        {
            armed = (id == 302);
            CHECK(MPU_xTaskGetCurrentTaskHandle() == NULL && id == 307);
            osr_vendor_pass();
        }
        break;
    case 3690:
        vTaskStartScheduler();
        osr_vendor_pass();
    case 1609:
        CHECK(!MPU_xTaskCreateStatic(unexpected, "lost", 256, NULL, 1, stack, &tcb));
        break;
    case 1830:
    case 1831:
        /* The wrapper propagates pdPASS even if the output handle was lost. */
        CHECK(MPU_xTaskCreateRestrictedStatic(&params, &handle) == (id == 1830 ? pdFAIL : pdPASS));
        CHECK(handle == NULL);
        break;
    case 2948:
        CHECK(!MPU_xQueueGenericCreateStatic(1, 1, &byte, &queue, queueQUEUE_TYPE_BASE));
        break;
    case 4251:
        CHECK(!MPU_xEventGroupCreateStatic(&group));
        break;
    default:
        __real_osr_boot_test_fail();
    }
    CHECK(!armed);
    CHECK(MPU_xEventGroupCreateStatic(&replacement) == (EventGroupHandle_t)1);
    osr_vendor_pass();
}
