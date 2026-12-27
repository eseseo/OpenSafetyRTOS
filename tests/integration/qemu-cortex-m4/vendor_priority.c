/* SPDX-License-Identifier: Apache-2.0 */
/* Independent scheduler fixture. All tasks, queues and list transitions
 * are real. The only seeded state is the initial tick near rollover. */
#define MPU_WRAPPERS_INCLUDED_FROM_API_FILE
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "timers.h"
#include "event_groups.h"
#include "stream_buffer.h"
#include "mpu_prototypes.h"

void osr_vendor_pass(void) __attribute__((noreturn));
int main(void);
void osr_vendor_irq(void);
#define CHECK(x) do { if (!(x)) { osr_boot_test_fail(); } } while (0)
static StaticTask_t tasks[3];
static StackType_t stacks[3][256] __attribute__((aligned(1024)));
static QueueHandle_t q;
static volatile unsigned phase;
static uint8_t token = 42;

void osr_vendor_irq(void)
{
    /* Deliberately defer the switch until the interrupted task peeks. */
    CHECK(xQueueSendFromISR(q, &token, NULL));
}

static void peer(void *arg)
{
    (void)arg;
    for (;;)
    {
        if (phase == 3)
        {
            phase = 0;
            vTaskResume((TaskHandle_t)&tasks[1]);
        }
        else if (phase == 2)
        {
            phase = 0;
            CHECK(xQueueSend(q, &token, 0));
        }
        else if (phase == 1)
        {
            phase = 0;
            uint8_t observed;
            *(volatile uint32_t *)0xe000e200UL = 1U << 9;
            __asm__ volatile("dsb\n isb" ::: "memory");
            CHECK(xQueuePeek(q, &observed, 0) && observed == token);
            vTaskDelay(100);
        }
        else
        {
            taskYIELD();
        }
    }
}

static void urgent(void *arg)
{
    (void)arg;
    uint8_t out;
    for (unsigned i = 0; i < 2; ++i)
    {
        CHECK(xQueuePeek(q, &out, portMAX_DELAY) && out == token);
        CHECK(xQueueReceive(q, &out, portMAX_DELAY) && out == token);
        vTaskSuspend(NULL);
    }
    osr_boot_test_fail();
}

static void exercise(void *arg)
{
    (void)arg;
    taskENTER_CRITICAL();
    CHECK(osr_test_tick != NULL);
    *osr_test_tick = portMAX_DELAY - 2U;
    taskEXIT_CRITICAL();
    vTaskDelay(5);
    CHECK(xTaskGetTickCount() < 100);
    /* The idle task remains ready at this same priority. */
    vTaskSuspend((TaskHandle_t)&tasks[0]);
    vTaskResume((TaskHandle_t)&tasks[0]);
    static StaticQueue_t queue;
    static uint8_t storage;
    q = xQueueCreateStatic(1, 1, &storage, &queue);
    CHECK(q);
    /* The higher priority task must run immediately and block in peek.
     * The driver then waits on the same queue, behind the first waiter. */
    const TaskParameters_t desc = { .pvTaskCode = urgent, .pcName = "urgent",
        .usStackDepth = 256, .uxPriority = portPRIVILEGE_BIT | 2,
        .puxStackBuffer = stacks[2], .pxTaskBuffer = &tasks[2] };
    CHECK(xTaskCreateRestrictedStatic(&desc, NULL));
    CHECK(eTaskGetState((TaskHandle_t)&tasks[2]) == eBlocked);
    *(volatile uint8_t *)0xe000e409UL = 0xa0;
    *(volatile uint32_t *)0xe000e100UL = 1U << 9;
    phase = 1;
    uint8_t out;
    /* Peer wakes the driver by peeking. Urgent consumes the token. */
    CHECK(!xQueueReceive(q, &out, 8));
    CHECK(!phase && eTaskGetState((TaskHandle_t)&tasks[2]) == eSuspended);
    CHECK(eTaskGetState((TaskHandle_t)&tasks[0]) == eBlocked);
    vTaskSuspend((TaskHandle_t)&tasks[0]);
    vTaskResume((TaskHandle_t)&tasks[0]);
    vTaskResume((TaskHandle_t)&tasks[2]);
    /* In the second round urgent peeks first, waking a lower priority task. */
    phase = 2;
    CHECK(!xQueueReceive(q, &out, 8));
    CHECK(!phase && eTaskGetState((TaskHandle_t)&tasks[2]) == eSuspended);
    osr_vendor_pass();
}

int main(void)
{
    TaskHandle_t peer_task = xTaskCreateStatic(peer, "peer", 256, NULL, portPRIVILEGE_BIT, stacks[0], &tasks[0]);
    TaskHandle_t driver = xTaskCreateStatic(exercise, "test", 256, NULL, portPRIVILEGE_BIT | 1, stacks[1], &tasks[1]);
    CHECK(driver && peer_task);
    vTaskSuspend(driver);
    CHECK(xTaskGetCurrentTaskHandle() == peer_task);
    /* Have the peer release the driver after scheduler start. */
    phase = 3;
    vTaskStartScheduler();
    return 1;
}
