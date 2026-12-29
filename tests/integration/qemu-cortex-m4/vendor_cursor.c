/* SPDX-License-Identifier: Apache-2.0 */
/* Isolated FreeRTOS coverage image. Deliberately advance a non-ready
 * list's cursor to its sole member before the kernel removes that member. */
#define MPU_WRAPPERS_INCLUDED_FROM_API_FILE
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "event_groups.h"

void osr_vendor_pass(void) __attribute__((noreturn));
void osr_vendor_irq(void);
int main(void);
#define CHECK(x) do { if (!(x)) { osr_boot_test_fail(); } } while (0)

enum operation { TIMEOUT, RECEIVE, BITS, NOTIFY, ISR_NOTIFY, ISR_GIVE, PENDING, DONE };
static volatile enum operation phase;
static volatile unsigned injections;
static TaskHandle_t waiter;
static QueueHandle_t queue;
static EventGroupHandle_t bits;
static ListItem_t *state_item, *event_item;
static List_t *state_list, *event_list;

static List_t *move_cursor(ListItem_t *item)
{
    List_t *list = item->pxContainer;
    CHECK(item->pvOwner == waiter && list && list->uxNumberOfItems == 1);
    CHECK(list->xListEnd.pxNext == item && list->xListEnd.pxPrevious == item);
    CHECK((void *)list->pxIndex == (void *)&list->xListEnd);
    list->pxIndex = item;
    ++injections;
    return list;
}

static void check_removed(const volatile List_t *list)
{
    CHECK(list && !list->uxNumberOfItems);
    const volatile void *end = &list->xListEnd;
    CHECK(list->pxIndex == end && list->xListEnd.pxNext == end && list->xListEnd.pxPrevious == end);
}

void osr_vendor_irq(void)
{
    BaseType_t wake = pdFALSE;
    if (phase == ISR_GIVE || phase == PENDING)
    {
        vTaskNotifyGiveFromISR(waiter, &wake);
    }
    else
    {
        CHECK(phase == ISR_NOTIFY);
        CHECK(xTaskNotifyFromISR(waiter, 1, eSetBits, &wake));
    }
    /* Caller verifies the pending list before requesting a switch. */
}

static void injector(void *arg)
{
    (void)arg;
    uint8_t value = 42;
    for (;;)
    {
        CHECK(eTaskGetState(waiter) == eBlocked);
        taskENTER_CRITICAL();
        state_list = move_cursor(state_item);
        event_list = NULL;
        if (phase == TIMEOUT || phase == RECEIVE || phase == BITS)
        {
            event_list = move_cursor(event_item);
        }
        taskEXIT_CRITICAL();
        switch (phase)
        {
        case TIMEOUT:
            while (phase == TIMEOUT) { __asm__ volatile("wfi"); }
            break;
        case RECEIVE: CHECK(xQueueSend(queue, &value, 0)); break;
        case BITS: (void)xEventGroupSetBits(bits, 1); break;
        case NOTIFY: CHECK(xTaskNotifyGive(waiter)); break;
        case PENDING:
        case ISR_GIVE:
        case ISR_NOTIFY:
            if (phase == PENDING) { vTaskSuspendAll(); }
            *(volatile uint32_t *)0xe000e200UL = 1U << 9;
            __asm__ volatile("dsb\n isb" ::: "memory");
            if (phase == PENDING)
            {
                event_list = move_cursor(event_item);
                (void)xTaskResumeAll();
            }
            else { taskYIELD(); }
            break;
        default: osr_boot_test_fail();
        }
    }
}

/* A stale lock flag must be released even if the wait times out.
 * No asynchronous queue producer is enabled during these four calls. */
static void stale_locks(void)
{
    static StaticQueue_t storage[2];
    static uint8_t payload;
    QueueHandle_t q = xQueueCreateStatic(1, 1, &payload, &storage[0]);
    uint8_t value = 7;
    for (unsigned i = 0; i < 4; ++i)
    {
        if (i == 2) { CHECK(xQueueSend(q, &value, 0)); }
        if (i == 3) { q = xQueueCreateStatic(1, 0, NULL, &storage[1]); }
        CHECK(q && *osr_test_rx == -1 && *osr_test_tx == -1);
        *osr_test_rx = 0;
        *osr_test_tx = 0;
        switch (i)
        {
        case 0: CHECK(!xQueuePeek(q, &value, 2)); break;
        case 1: CHECK(!xQueueReceive(q, &value, 2)); break;
        case 2: CHECK(!xQueueSend(q, &value, 2)); break;
        default: CHECK(!xQueueSemaphoreTake(q, 2)); break;
        }
        CHECK(*osr_test_rx == -1 && *osr_test_tx == -1);
    }
    /* A corrupted tag alone does not trip the held-mutex assertion. */
    *osr_test_head = NULL;
    *osr_test_holder = NULL;
    CHECK(xQueueGiveFromISR(q, NULL));
}

static void consumer(void *arg)
{
    (void)arg;
    uint8_t value = 0;
    state_item = osr_test_state;
    event_item = osr_test_event;
    *(volatile uint8_t *)0xe000e409UL = 0xa0;
    *(volatile uint32_t *)0xe000e100UL = 1U << 9;
    for (phase = TIMEOUT; phase < DONE; ++phase)
    {
        state_list = NULL;
        event_list = NULL;
        switch (phase)
        {
        case TIMEOUT: CHECK(!xQueueReceive(queue, &value, 10)); break;
        case RECEIVE: CHECK(xQueueReceive(queue, &value, portMAX_DELAY) && value == 42); break;
        case BITS: CHECK(xEventGroupWaitBits(bits, 1, pdTRUE, pdTRUE, portMAX_DELAY) == 1); break;
        default: CHECK(ulTaskNotifyTake(pdTRUE, portMAX_DELAY) == 1); break;
        }
        check_removed(state_list);
        if (phase <= BITS || phase == PENDING) { check_removed(event_list); }
    }
    CHECK(injections == 11);
    vTaskSuspend((TaskHandle_t)arg);
    stale_locks();
    osr_vendor_pass();
}

int main(void)
{
    static StaticQueue_t control;
    static uint8_t storage;
    static StaticEventGroup_t event;
    static StaticTask_t tasks[2];
    static StackType_t stacks[2][256] __attribute__((aligned(1024)));
    queue = xQueueCreateStatic(1, 1, &storage, &control);
    bits = xEventGroupCreateStatic(&event);
    waiter = xTaskCreateStatic(consumer, "waiter", 256, &tasks[1], portPRIVILEGE_BIT | 2, stacks[0], &tasks[0]);
    CHECK(queue && bits && waiter);
    CHECK(xTaskCreateStatic(injector, "inject", 256, NULL, portPRIVILEGE_BIT | 1, stacks[1], &tasks[1]));
    vTaskStartScheduler();
    return 1;
}
