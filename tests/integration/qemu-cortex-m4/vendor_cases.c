/* SPDX-License-Identifier: Apache-2.0 */
/* Coverage-only, single-core FreeRTOS V11.3.1 API exerciser. */
#define MPU_WRAPPERS_INCLUDED_FROM_API_FILE
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "timers.h"
#include "event_groups.h"
#include "stream_buffer.h"
#include "mpu_prototypes.h"

void osr_vendor_pass(void) __attribute__((noreturn));
void osr_vendor_irq(void);
int main(void);
#define CHECK(x) do { if (!(x)) { fail(__LINE__); } } while (0)
static void fail(unsigned line)
{
    char msg[] = "vendor failure 0000\n";
    for (unsigned i = 19; i > 15; --i)
    {
        msg[i-1] = (char)('0' + line % 10);
        line /= 10;
    }
    __asm__ volatile("mov r0, #4\n mov r1, %0\n bkpt 0xab" :: "r"(msg) : "r0","r1","memory");
    osr_boot_test_fail();
}

static StaticTask_t high_tcb, low_tcb;
static StackType_t high_stack[512] __attribute__((aligned(2048)));
static StackType_t low_stack[256] __attribute__((aligned(1024)));
static TaskHandle_t high, low, internal;
static StaticQueue_t qs, ss;
static StaticEventGroup_t es;
static uint8_t bytes[2];
static QueueHandle_t q, sem;
static EventGroupHandle_t group;
static volatile unsigned action;
static uint8_t value = 73;

static void bad_handles(uintptr_t id)
{
    QueueHandle_t bad = (QueueHandle_t)id;
    EventGroupHandle_t eg = (EventGroupHandle_t)id;
    TaskHandle_t task = (TaskHandle_t)id;
    StaticTask_t *t;
    StackType_t *stack;
    StaticQueue_t *queue;
    StaticEventGroup_t *event;
    uint8_t *storage;
    CHECK(!MPU_xQueueGenericGetStaticBuffers(bad, &storage, &queue));
    CHECK(!MPU_xQueueGenericReset(bad, pdFALSE));
    CHECK(!MPU_xQueueGenericSend(bad, &value, 0, queueSEND_TO_BACK));
    CHECK(!MPU_xQueueReceive(bad, &value, 0));
    CHECK(!MPU_xQueuePeek(bad, &value, 0));
    CHECK(!MPU_xQueueSemaphoreTake(bad, 0));
    CHECK(!MPU_uxQueueMessagesWaiting(bad) && !MPU_uxQueueSpacesAvailable(bad));
    CHECK(!MPU_xEventGroupGetStaticBuffer(eg, &event));
    CHECK(!MPU_xEventGroupWaitBits(eg, 1, pdTRUE, pdTRUE, 0));
    CHECK(!MPU_xEventGroupSync(eg, 1, 1, 0));
    CHECK(!MPU_xEventGroupClearBits(eg, 1) && !MPU_xEventGroupSetBits(eg, 1));
    CHECK(!MPU_xTaskGetStaticBuffers(task, &stack, &t));
    CHECK(MPU_pcTaskGetName(task) == NULL);
    CHECK(MPU_eTaskGetState(task) == eInvalid);
    MPU_vTaskAllocateMPURegions(task, NULL);
    MPU_vTaskSuspend(task);
    MPU_vTaskResume(task);
    CHECK(!MPU_xTaskGenericNotify(task, 0, 1, eSetBits, NULL));
    CHECK(!MPU_xTaskGenericNotifyStateClear(task, 0));
    CHECK(!MPU_ulTaskGenericNotifyValueClear(task, 0, 1));
    vGrantAccessToKernelObject(task, 1);
    vRevokeAccessToKernelObject(task, 1);
    MPU_vEventGroupDelete(eg);
    MPU_vQueueDelete(bad);
}

static void irq_bad(uintptr_t id)
{
    QueueHandle_t bad = (QueueHandle_t)id;
    TaskHandle_t task = (TaskHandle_t)id;
    CHECK(!MPU_xQueueGenericSendFromISR(bad, &value, NULL, queueSEND_TO_BACK));
    CHECK(!MPU_xQueueReceiveFromISR(bad, &value, NULL));
    CHECK(!MPU_xQueuePeekFromISR(bad, &value));
    CHECK(!MPU_xQueueGiveFromISR(bad, NULL));
    (void)MPU_xQueueIsQueueEmptyFromISR(bad);
    (void)MPU_xQueueIsQueueFullFromISR(bad);
    CHECK(!MPU_uxQueueMessagesWaitingFromISR(bad));
    CHECK(!MPU_xEventGroupGetBitsFromISR((EventGroupHandle_t)id));
    CHECK(!MPU_xTaskResumeFromISR(task));
    CHECK(!MPU_xTaskGenericNotifyFromISR(task, 0, 1, eSetBits, NULL, NULL));
    MPU_vTaskGenericNotifyGiveFromISR(task, 0, NULL);
}

void osr_vendor_irq(void)
{
    uint8_t out = 0;
    BaseType_t wake = pdFALSE;
    uint32_t old;
    switch (action)
    {
    case 0:
        irq_bad(9);
        irq_bad(4);
        CHECK(MPU_xQueueIsQueueEmptyFromISR(q));
        CHECK(!MPU_xQueueIsQueueFullFromISR(q));
        CHECK(!MPU_xQueueReceiveFromISR(q, &out, NULL));
        CHECK(!MPU_xQueuePeekFromISR(q, &out));
        CHECK(MPU_xQueueGenericSendFromISR(q, &value, NULL, queueSEND_TO_BACK));
        CHECK(MPU_xQueueGenericSendFromISR(q, &value, NULL, queueSEND_TO_FRONT));
        CHECK(MPU_xQueueIsQueueFullFromISR(q) && !MPU_xQueueIsQueueEmptyFromISR(q));
        CHECK(!MPU_xQueueGenericSendFromISR(q, &value, NULL, queueSEND_TO_BACK));
        CHECK(MPU_uxQueueMessagesWaitingFromISR(q) == 2);
        CHECK(MPU_xQueuePeekFromISR(q, &out) && out == value);
        CHECK(MPU_xQueueReceiveFromISR(q, &out, NULL));
        CHECK(MPU_xQueueReceiveFromISR(q, &out, NULL));
        CHECK(MPU_xQueueGiveFromISR(sem, NULL));
        CHECK(!MPU_xQueueGiveFromISR(sem, NULL));
        CHECK(MPU_xQueueReceiveFromISR(sem, NULL, NULL));
        CHECK(MPU_xQueueGenericSendFromISR(sem, NULL, NULL, queueSEND_TO_BACK));
        CHECK(MPU_xQueueReceiveFromISR(sem, NULL, NULL));
        CHECK(!MPU_xEventGroupGetBitsFromISR(group));
        CHECK(!MPU_xEventGroupGetBitsFromISR((EventGroupHandle_t)q));
        CHECK(!MPU_xTaskResumeFromISR(high));
        CHECK(MPU_xTaskGenericNotifyFromISR(high, 0, 1, eSetBits, &old, NULL));
        CHECK(!MPU_xTaskGenericNotifyFromISR(high, 0, 1, eSetValueWithoutOverwrite, NULL, NULL));
        CHECK(MPU_xTaskGenericNotifyFromISR(high, 0, 3, eSetValueWithOverwrite, NULL, NULL));
        CHECK(MPU_xTaskGenericNotifyFromISR(high, 0, 0, eIncrement, NULL, NULL));
        CHECK(MPU_xTaskGenericNotifyFromISR(high, 0, 0, eNoAction, NULL, NULL));
        MPU_vTaskGenericNotifyGiveFromISR(high, 0, NULL);
        break;
    case 1: CHECK(MPU_xQueueGenericSendFromISR(q, &value, &wake, queueSEND_TO_BACK)); break;
    case 2: CHECK(MPU_xQueueReceiveFromISR(q, &out, &wake)); break;
    case 3: CHECK(MPU_xQueueGiveFromISR(sem, &wake)); break;
    case 4: CHECK(MPU_xTaskGenericNotifyFromISR(high, 0, 2, eSetValueWithoutOverwrite, &old, &wake)); break;
    case 5: MPU_vTaskGenericNotifyGiveFromISR(high, 0, &wake); break;
    case 6: wake = MPU_xTaskResumeFromISR(high); break;
    case 13:
    case 14:
    case 15:
        /* Cross the lock counter saturation bound (three tasks). */
        for (unsigned i = 0; i < 4; ++i)
        {
            if (action == 14) { CHECK(MPU_xQueueReceiveFromISR(q, &out, NULL)); }
            if (action == 15) { CHECK(MPU_xQueueGiveFromISR(sem, NULL)); }
            else { CHECK(MPU_xQueueGenericSendFromISR(q, &value, NULL, queueSEND_TO_BACK)); }
            if (action != 14) { CHECK(MPU_xQueueReceiveFromISR(action == 15 ? sem : q, &out, NULL)); }
        }
        if (action == 13) { CHECK(MPU_xQueueGenericSendFromISR(q, &value, NULL, queueSEND_TO_BACK)); }
        if (action == 14) { CHECK(MPU_xQueueReceiveFromISR(q, &out, NULL)); }
        if (action == 15) { CHECK(MPU_xQueueGiveFromISR(sem, NULL)); }
        break;
    case 20: vTaskGenericNotifyGiveFromISR(low, 0, NULL); break;
    case 21: CHECK(xTaskNotifyFromISR(low, 1, eIncrement, NULL)); break;
    case 22: CHECK(!xTaskResumeFromISR(low)); break;
    case 23: CHECK(!xTaskResumeFromISR(internal)); break;
    case 24: CHECK(MPU_xQueueGenericSendFromISR(q, &value, NULL, queueSEND_TO_BACK)); break;
    case 25: CHECK(MPU_xQueueReceiveFromISR(q, &out, NULL)); break;
    case 26: CHECK(MPU_xQueueGiveFromISR(sem, NULL)); break;
    case 27: CHECK(xTaskNotifyFromISR(internal, 1, eIncrement, NULL)); break;
    case 28: vTaskGenericNotifyGiveFromISR(internal, 0, NULL); break;
    case 16: CHECK(MPU_xQueueGenericSendFromISR(q, &value, NULL, queueOVERWRITE)); break;
    default: fail(__LINE__);
    }
    action = 0;
    portYIELD_FROM_ISR(wake);
}

static void fire(void)
{
    *(volatile uint32_t *)0xe000e200UL = 1U << 9;
    __asm__ volatile("dsb\n isb" ::: "memory");
}

/* The real kernel executes both sides of each scheduling boundary. The
 * linker wrappers only pend IRQ9, without changing any kernel return. */
static unsigned at_expiry, at_critical, at_resume;
static EventBits_t late_bits;
void __real_vPortEnterCritical(void);
void __wrap_vPortEnterCritical(void);
BaseType_t __real_xTaskResumeAll(void);
BaseType_t __wrap_xTaskResumeAll(void);
TickType_t __real_uxTaskResetEventItemValue(void);
TickType_t __wrap_uxTaskResetEventItemValue(void);

void __wrap_vPortEnterCritical(void)
{
    if (at_critical)
    {
        const unsigned event = at_critical;
        at_critical = 0;
        if (event == 1) { taskYIELD(); }
        else { action = event; fire(); }
    }
    __real_vPortEnterCritical();
}

BaseType_t __wrap_xTaskResumeAll(void)
{
    if (at_resume)
    {
        at_resume = 0;
        taskYIELD();
    }
    return __real_xTaskResumeAll();
}

TickType_t __wrap_uxTaskResetEventItemValue(void)
{
    if (late_bits)
    {
        const EventBits_t bits = late_bits;
        late_bits = 0;
        (void)MPU_xEventGroupSetBits(group, bits);
    }
    return __real_uxTaskResetEventItemValue();
}

static void race_tests(void)
{
    uint8_t out;
    at_critical = 1;
    CHECK(!ulTaskNotifyTake(pdTRUE, 1) && !at_critical);
    at_critical = 1;
    CHECK(!xTaskNotifyWait(0, UINT32_MAX, NULL, 1) && !at_critical);
    at_critical = 28;
    CHECK(ulTaskNotifyTake(pdTRUE, 100) == 1 && !at_critical);
    at_critical = 27;
    CHECK(xTaskNotifyWait(0, UINT32_MAX, NULL, 100) && !at_critical);
    at_resume = 1;
    CHECK(!MPU_xQueuePeek(q, &out, 1) && !at_resume);
    at_resume = 1;
    CHECK(!MPU_xQueueReceive(q, &out, 1) && !at_resume);
    at_resume = 1;
    CHECK(!MPU_xQueueSemaphoreTake(sem, 1) && !at_resume);
    CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK));
    CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK));
    at_resume = 1;
    CHECK(!MPU_xQueueGenericSend(q, &value, 1, queueSEND_TO_BACK) && !at_resume);
    CHECK(MPU_xQueueGenericReset(q, pdFALSE));
    at_expiry = 13;
    CHECK(MPU_xQueuePeek(q, &out, 1) && !at_expiry);
    CHECK(MPU_xQueueReceive(q, &out, 0));
    at_expiry = 13;
    CHECK(MPU_xQueueReceive(q, &out, 1) && !at_expiry);
    at_expiry = 15;
    CHECK(MPU_xQueueSemaphoreTake(sem, 1) && !at_expiry);
    for (BaseType_t clear = 0; clear < 2; ++clear)
    {
        late_bits = 1;
        at_resume = 1;
        CHECK(MPU_xEventGroupWaitBits(group, 1, clear, pdTRUE, 1) == 1);
        CHECK(!late_bits && !at_resume);
        CHECK(MPU_xEventGroupClearBits(group, 1) == (clear ? 0U : 1U));
    }
    late_bits = 2;
    at_resume = 1;
    CHECK(MPU_xEventGroupSync(group, 1, 3, 1) == 3);
    CHECK(!late_bits && !at_resume);
}

static unsigned before_wait, after_wait;
BaseType_t __real_xTaskCheckForTimeOut(TimeOut_t *timeout, TickType_t *ticks);
BaseType_t __wrap_xTaskCheckForTimeOut(TimeOut_t *timeout, TickType_t *ticks);
void __real_vTaskPlaceOnEventList(List_t *list, TickType_t ticks);
void __wrap_vTaskPlaceOnEventList(List_t *list, TickType_t ticks);

BaseType_t __wrap_xTaskCheckForTimeOut(TimeOut_t *timeout, TickType_t *ticks)
{
    if (before_wait)
    {
        action = before_wait;
        before_wait = 0;
        fire();
    }
    BaseType_t expired = __real_xTaskCheckForTimeOut(timeout, ticks);
    if (expired && at_expiry)
    {
        action = at_expiry;
        at_expiry = 0;
        fire();
    }
    return expired;
}

void __wrap_vTaskPlaceOnEventList(List_t *list, TickType_t ticks)
{
    __real_vTaskPlaceOnEventList(list, ticks);
    if (after_wait)
    {
        action = after_wait;
        after_wait = 0;
        fire();
    }
}

static void locked_queue(void)
{
    uint8_t out;
    CHECK(!MPU_xQueuePeek(q, &out, 0));
    CHECK(!MPU_xQueueSemaphoreTake(q, 0));
    CHECK(!MPU_xQueueReceive(sem, NULL, 0));
    CHECK(!MPU_xQueuePeek(sem, NULL, 0));
    for (unsigned i = 0; i < 2; ++i)
    {
        unsigned *hook = i ? &after_wait : &before_wait;
        *hook = 13;
        CHECK(MPU_xQueueReceive(q, &out, 100) && out == value && !*hook);
        *hook = 13;
        CHECK(MPU_xQueuePeek(q, &out, 100) && out == value && !*hook);
        CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK));
        *hook = 14;
        CHECK(MPU_xQueueGenericSend(q, &value, 100, queueSEND_TO_BACK) && !*hook);
        CHECK(MPU_xQueueGenericReset(q, pdFALSE));
        *hook = 15;
        CHECK(MPU_xQueueSemaphoreTake(sem, 100) && !*hook);
    }
}

static volatile unsigned background, started;
static void background_operation(unsigned op)
{
    uint8_t out;
    started = op;
    switch (op)
    {
    case 1: CHECK(MPU_xQueueReceive(q, &out, portMAX_DELAY)); break;
    case 2: CHECK(MPU_xQueueGenericSend(q, &value, portMAX_DELAY, queueSEND_TO_BACK)); break;
    case 3: CHECK(MPU_xQueueSemaphoreTake(sem, portMAX_DELAY)); break;
    case 4: CHECK(MPU_xQueueGenericSend(sem, NULL, portMAX_DELAY, queueSEND_TO_BACK)); break;
    case 5: CHECK(MPU_xEventGroupWaitBits(group, 1, pdTRUE, pdFALSE, portMAX_DELAY) == 1); break;
    case 6: (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY); break;
    case 7: vTaskDelay(portMAX_DELAY); break;
    case 8: vTaskSuspend(NULL); break;
    default: fail(__LINE__);
    }
}

static void block_worker(unsigned op)
{
    started = 0;
    background = op;
    vTaskDelay(4);
    CHECK(started == op);
    CHECK(eTaskGetState(low) == (op == 8 ? eSuspended : eBlocked));
    vTaskResume(low); /* An indefinite event wait is not a suspension. */
}

static void priorities(void)
{
    uint8_t out;
    vTaskResume(internal);
    vTaskResume(low);
    block_worker(1);
    vTaskSuspend(low);
    CHECK(eTaskGetState(low) == eSuspended);
    vTaskResume(low);
    CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK));
    block_worker(1);
    CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK));
    block_worker(1);
    action = 1;
    fire();
    block_worker(3);
    action = 3;
    fire();
    block_worker(5);
    CHECK(MPU_xEventGroupSetBits(group, 2) == 2);
    CHECK(MPU_xEventGroupClearBits(group, 2) == 2);
    CHECK(!MPU_xEventGroupSetBits(group, 1));
    block_worker(6);
    CHECK(xTaskNotifyGive(low));
    block_worker(6);
    action = 20;
    fire();
    block_worker(6);
    action = 21;
    fire();
    block_worker(6);
    vTaskSuspend(low);
    CHECK(eTaskGetState(low) == eSuspended);
    vTaskResume(low);
    block_worker(7);
    vTaskSuspend(low);
    vTaskResume(low);
    block_worker(8);
    vTaskSuspend(low);
    action = 22;
    fire();
    CHECK(eTaskGetState(low) == eReady);
    CHECK(MPU_xQueueGenericSend(sem, NULL, 0, queueSEND_TO_BACK));
    block_worker(4);
    CHECK(MPU_xQueueSemaphoreTake(sem, 0));
    vTaskDelay(3);
    CHECK(MPU_xQueueSemaphoreTake(sem, 0));
    for (unsigned i = 0; i < 3; ++i)
    {
        CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK));
        CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK));
        block_worker(2);
        if (i == 0) { CHECK(MPU_xQueueReceive(q, &out, 0)); }
        else if (i == 1) { action = 2; fire(); }
        else { CHECK(MPU_xQueueGenericReset(q, pdFALSE)); }
        vTaskDelay(3);
        CHECK(MPU_xQueueGenericReset(q, pdFALSE));
    }
    vTaskSuspendAll();
    (void)xTaskIncrementTick();
    taskYIELD();
    (void)xTaskResumeAll();
}

static void worker(void *arg)
{
    (void)arg;
    for (;;)
    {
        const unsigned op = action;
        if (background != 0)
        {
            const unsigned job = background;
            background = 0;
            background_operation(job);
        }
        else if (op == 0)
        {
            vTaskDelay(1);
        }
        else if (op <= 6)
        {
            if (op >= 4)
            {
                vTaskSuspendAll();
                fire();
                CHECK(eTaskGetState(internal) == eReady);
                if (op == 6) { action = 23; fire(); }
                (void)xTaskResumeAll();
            }
            else { fire(); }
        }
        else
        {
            action = 0;
            switch (op)
            {
            case 17:
            case 18:
            case 19:
                action = op - 13;
                fire();
                break;
            case 24:
            case 25:
            case 26:
            case 27:
            case 28:
                action = op;
                fire();
                break;
            case 29: CHECK(MPU_xQueueGenericReset(q, pdFALSE)); break;
            case 30: CHECK(MPU_xQueueReceive(q, &value, 0)); break;
            case 31: CHECK(MPU_xQueueSemaphoreTake(sem, 0)); break;
            case 32:
                before_wait = 13;
                CHECK(MPU_xQueueReceive(q, &value, 20) && !before_wait);
                break;
            case 33:
                before_wait = 14;
                CHECK(!MPU_xQueueGenericSend(q, &value, 1, queueSEND_TO_BACK) && !before_wait);
                break;
            case 7: CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK)); break;
            case 8: CHECK(MPU_xQueueGenericSend(sem, NULL, 0, queueSEND_TO_BACK)); break;
            case 9:
                CHECK(MPU_xEventGroupSetBits(group, 1) == 1);
                (void)MPU_xEventGroupSetBits(group, 2);
                break;
            case 10: (void)MPU_xEventGroupSetBits(group, 2); break;
            case 11: CHECK(xTaskNotify(internal, 7, eSetBits)); break;
            case 12: MPU_vEventGroupDelete(group); break;
            default: fail(__LINE__);
            }
        }
    }
}

static void object_tests(void)
{
    StaticTask_t *t;
    StackType_t *stack;
    StaticQueue_t *queue;
    StaticEventGroup_t *event;
    uint8_t *storage;
    CHECK(MPU_xTaskGetStaticBuffers(high, &stack, &t) && stack == high_stack && t == &high_tcb);
    CHECK(xTaskGetStaticBuffers(NULL, &stack, &t) && t == &high_tcb);
    CHECK(MPU_xTaskGetStaticBuffers(NULL, &stack, &t) && t == &high_tcb);
    CHECK(MPU_pcTaskGetName(high)[0] == 'd' && MPU_pcTaskGetName(NULL)[0] == 'd');
    CHECK(MPU_xQueueGenericGetStaticBuffers(q, &storage, &queue) && storage == bytes && queue == &qs);
    CHECK(MPU_xQueueGenericGetStaticBuffers(sem, NULL, &queue) && queue == &ss);
    CHECK(MPU_xEventGroupGetStaticBuffer(group, &event) && event == &es);
    CHECK(!MPU_xQueueGenericCreateStatic(1, 1, bytes, &qs, queueQUEUE_TYPE_BASE));
    CHECK(!MPU_xEventGroupCreateStatic(&es));
    CHECK(!MPU_xTaskCreateStatic(worker, "overflow", 256, NULL, 1, low_stack, &low_tcb));
    TaskParameters_t params = { .pvTaskCode = worker, .pcName = "overflow", .usStackDepth = 256,
                                .puxStackBuffer = low_stack, .pxTaskBuffer = &low_tcb };
    CHECK(!MPU_xTaskCreateRestrictedStatic(&params, NULL));
    vGrantAccessToKernelObject(NULL, 0);
    vRevokeAccessToKernelObject(NULL, 0);
    vGrantAccessToKernelObject(NULL, 2);
    vRevokeAccessToKernelObject(NULL, 2);
    vGrantAccessToKernelObject(high, 2);
    vRevokeAccessToKernelObject(high, 2);
    CHECK(!MPU_xQueueGenericSend(q, NULL, 0, queueSEND_TO_BACK));
    CHECK(!MPU_xQueueGenericSend(q, &value, 0, queueOVERWRITE));
    CHECK(!MPU_xQueuePeek(q, NULL, 0) && !MPU_xQueueReceive(q, NULL, 0));
    CHECK(!MPU_xEventGroupWaitBits(group, 0, pdTRUE, pdTRUE, 0));
    CHECK(!MPU_xEventGroupWaitBits(group, 0x80000000UL, pdTRUE, pdTRUE, 0));
    CHECK(!MPU_xEventGroupSync(group, 0, 0, 0));
    CHECK(!MPU_xEventGroupSync(group, 0, 0x80000000UL, 0));
    CHECK(!MPU_xEventGroupClearBits(group, 0x80000000UL));
    CHECK(!MPU_xEventGroupSetBits(group, 0x80000000UL));
}

static void notify_tests(void)
{
    uint32_t old;
    CHECK(!MPU_xTaskGenericNotifyEntry(NULL));
    CHECK(!MPU_xTaskGenericNotifyWaitEntry(NULL));
    CHECK(!MPU_xEventGroupWaitBitsEntry(NULL));
    CHECK(!MPU_xTaskGenericNotify(high, 1, 1, eSetBits, NULL));
    CHECK(!MPU_xTaskGenericNotify(high, 0, 1, (eNotifyAction)9, NULL));
    CHECK(!MPU_xTaskGenericNotifyWait(1, 0, 0, NULL, 0));
    CHECK(!MPU_ulTaskGenericNotifyTake(1, pdTRUE, 0));
    CHECK(!MPU_xTaskGenericNotifyStateClear(high, 1));
    CHECK(!MPU_ulTaskGenericNotifyValueClear(high, 1, 1));
    CHECK(MPU_xTaskGenericNotify(high, 0, 0, eNoAction, &old));
    CHECK(!MPU_xTaskGenericNotify(high, 0, 1, eSetValueWithoutOverwrite, NULL));
    CHECK(MPU_xTaskGenericNotify(high, 0, 3, eSetValueWithOverwrite, NULL));
    CHECK(MPU_xTaskGenericNotify(high, 0, 0, eIncrement, NULL));
    CHECK(MPU_xTaskGenericNotify(high, 0, 2, eSetBits, NULL));
    CHECK(MPU_ulTaskGenericNotifyValueClear(high, 0, 2) == 6);
    CHECK(MPU_xTaskGenericNotifyStateClear(high, 0));
    CHECK(MPU_xTaskGenericNotify(high, 0, 0, eSetValueWithoutOverwrite, NULL));
    CHECK(MPU_xTaskGenericNotifyWait(0, 0, 0, NULL, 0));
    CHECK(!ulTaskNotifyTake(pdFALSE, 0));
    CHECK(!ulTaskNotifyTake(pdTRUE, 1));
    CHECK(!xTaskNotifyWait(0, 0, NULL, 1));
    TimeOut_t timeout;
    TickType_t ticks = 100;
    MPU_vTaskSetTimeOutState(NULL);
    MPU_vTaskSetTimeOutState(&timeout);
    (void)MPU_xTaskCheckForTimeOut(NULL, &ticks);
    (void)MPU_xTaskCheckForTimeOut(&timeout, NULL);
    CHECK(!MPU_xTaskCheckForTimeOut(&timeout, &ticks));
    timeout.xOverflowCount--;
    timeout.xTimeOnEntering = portMAX_DELAY;
    CHECK(!MPU_xTaskCheckForTimeOut(&timeout, &ticks));
    timeout.xOverflowCount--;
    CHECK(MPU_xTaskCheckForTimeOut(&timeout, &ticks));
    vTaskDelay(0);
    (void)xTaskCatchUpTicks(2);
}

static void waits(void)
{
    uint8_t out;
    CHECK(!MPU_xQueuePeek(q, &out, 1));
    CHECK(!MPU_xQueueReceive(q, &out, 1));
    CHECK(!MPU_xQueueSemaphoreTake(sem, 1));
    CHECK(!MPU_xEventGroupWaitBits(group, 1, pdFALSE, pdFALSE, 1));
    CHECK(MPU_xEventGroupSync(group, 1, 3, 1) == 1);
    CHECK(MPU_xEventGroupSync(group, 1, 3, 0) == 1);
    CHECK(MPU_xEventGroupClearBits(group, 1) == 1);
    CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_FRONT));
    CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK));
    CHECK(!MPU_xQueueGenericSend(q, &value, 1, queueSEND_TO_BACK));
    action = 2;
    CHECK(MPU_xQueueGenericSend(q, &value, portMAX_DELAY, queueSEND_TO_BACK));
    CHECK(MPU_xQueueGenericReset(q, pdFALSE));
    for (unsigned i = 24; i <= 31; ++i)
    {
        action = i;
        switch (i)
        {
        case 24: CHECK(MPU_xQueueReceive(q, &out, portMAX_DELAY)); break;
        case 26: CHECK(MPU_xQueueSemaphoreTake(sem, portMAX_DELAY)); break;
        case 27:
        case 28: CHECK(ulTaskNotifyTake(pdTRUE, portMAX_DELAY) == 1); break;
        case 31:
            CHECK(MPU_xQueueGenericSend(sem, NULL, 0, queueSEND_TO_BACK));
            CHECK(MPU_xQueueGenericSend(sem, NULL, portMAX_DELAY, queueSEND_TO_BACK));
            CHECK(MPU_xQueueSemaphoreTake(sem, 0));
            break;
        default:
            CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK));
            CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK));
            CHECK(MPU_xQueueGenericSend(q, &value, portMAX_DELAY, queueSEND_TO_BACK));
            CHECK(MPU_xQueueGenericReset(q, pdFALSE));
            break;
        }
    }
    /* A lower priority locker must yield to a previously blocked task. */
    action = 32;
    CHECK(MPU_xQueuePeek(q, &out, portMAX_DELAY));
    vTaskDelay(4);
    CHECK(!MPU_uxQueueMessagesWaiting(q));
    CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK));
    CHECK(MPU_xQueueGenericSend(q, &value, 0, queueSEND_TO_BACK));
    action = 33;
    CHECK(MPU_xQueueGenericSend(q, &value, portMAX_DELAY, queueSEND_TO_BACK));
    vTaskDelay(4);
    CHECK(MPU_xQueueGenericReset(q, pdFALSE));
    action = 7;
    CHECK(MPU_xQueuePeek(q, &out, portMAX_DELAY) && out == value);
    CHECK(MPU_xQueueReceive(q, &out, 0));
    action = 8;
    CHECK(MPU_xQueueSemaphoreTake(sem, portMAX_DELAY));
    action = 9;
    CHECK(MPU_xEventGroupWaitBits(group, 3, pdTRUE, pdTRUE, portMAX_DELAY) == 3);
    action = 10;
    CHECK(MPU_xEventGroupWaitBits(group, 3, pdFALSE, pdFALSE, portMAX_DELAY) == 2);
    CHECK(MPU_xEventGroupClearBits(group, 3) == 2);
    action = 10;
    CHECK(MPU_xEventGroupSync(group, 1, 3, portMAX_DELAY) == 3);
    action = 11;
    CHECK(xTaskNotifyWait(0, UINT32_MAX, NULL, portMAX_DELAY));
    action = 12;
    CHECK(!MPU_xEventGroupWaitBits(group, 1, pdTRUE, pdTRUE, portMAX_DELAY));
}

static void driver(void *arg)
{
    (void)arg;
    internal = xTaskGetCurrentTaskHandle();
    vTaskResume(low);
    CHECK(internal == xTaskGetCurrentTaskHandleForCore(0));
    CHECK(xTaskGetCurrentTaskHandleForCore(1) == NULL);
    CHECK(MPU_xTaskGetCurrentTaskHandle() == high);
    bad_handles(9);
    bad_handles(4);
    q = MPU_xQueueGenericCreateStatic(2, 1, bytes, &qs, queueQUEUE_TYPE_BASE);
    sem = MPU_xQueueGenericCreateStatic(1, 0, NULL, &ss, queueQUEUE_TYPE_BINARY_SEMAPHORE);
    group = MPU_xEventGroupCreateStatic(&es);
    CHECK(q && sem && group);
    *(volatile uint8_t *)0xe000e409UL = 0xa0;
    *(volatile uint32_t *)0xe000e100UL = 1U << 9;
    fire();
    CHECK(ulTaskNotifyTake(pdTRUE, 0) == 5);
    race_tests();
    locked_queue();
    object_tests();
    notify_tests();
    action = 1;
    uint8_t out;
    CHECK(MPU_xQueueReceive(q, &out, portMAX_DELAY) && out == value);
    action = 3;
    CHECK(MPU_xQueueSemaphoreTake(sem, portMAX_DELAY));
    action = 4;
    CHECK(ulTaskNotifyTake(pdFALSE, portMAX_DELAY) == 2);
    CHECK(ulTaskNotifyTake(pdTRUE, 0) == 1);
    action = 5;
    CHECK(ulTaskNotifyTake(pdTRUE, portMAX_DELAY) == 1);
    for (unsigned op = 4; op <= 6; ++op)
    {
        action = op + 13;
        if (op == 6) { vTaskSuspend(NULL); }
        else { CHECK(ulTaskNotifyTake(pdTRUE, portMAX_DELAY) != 0); }
    }
    action = 6;
    vTaskSuspend(NULL);
    priorities();
    waits();
    MPU_vQueueDelete(q);
    MPU_vQueueDelete(sem);
    q = MPU_xQueueGenericCreateStatic(1, 1, bytes, &qs, queueQUEUE_TYPE_BASE);
    CHECK(q && MPU_xQueueGenericSend(q, &value, 0, queueOVERWRITE));
    CHECK(MPU_xQueueGenericSend(q, &value, 0, queueOVERWRITE));
    action = 16;
    fire();
    static StaticTask_t extra;
    static StackType_t extra_stack[128] __attribute__((aligned(512)));
    const TaskParameters_t desc = { .pvTaskCode = worker, .pcName = NULL, .usStackDepth = 128,
        .uxPriority = portPRIVILEGE_BIT, .puxStackBuffer = extra_stack, .pxTaskBuffer = &extra };
    CHECK(MPU_xTaskCreateRestrictedStatic(&desc, NULL) == pdPASS);
    MPU_vTaskAllocateMPURegions(high, NULL);
    MPU_vTaskAllocateMPURegions(NULL, NULL);
    osr_vendor_pass();
}

int main(void)
{
    vTaskResetState();
    CHECK(MPU_xTaskGetCurrentTaskHandle() == NULL);
    List_t max_list;
    ListItem_t last = {0};
    vListInitialise(&max_list);
    vListInitialiseItem(&last);
    listSET_LIST_ITEM_VALUE(&last, portMAX_DELAY);
    vListInsert(&max_list, &last);
    CHECK(uxListRemove(&last) == 0);
    low = xTaskCreateStatic(worker, "long-worker-name", 256, NULL, portPRIVILEGE_BIT | 1U, low_stack, &low_tcb);
    CHECK(low);
    CHECK(xTaskNotify(low, 0, (eNotifyAction)9) == pdPASS);
    CHECK(xTaskNotifyFromISR(low, 0, (eNotifyAction)9, NULL) == pdPASS);
    CHECK(xTaskNotifyStateClear(low));
    CHECK(!MPU_xTaskGetCurrentTaskHandle());
    vTaskSuspend(NULL);
    CHECK(!xTaskGetCurrentTaskHandle());
    high = MPU_xTaskCreateStatic(driver, "driver", 512, NULL, portPRIVILEGE_BIT | 2U, high_stack, &high_tcb);
    CHECK(high);
    vTaskStartScheduler();
    return 1;
}
