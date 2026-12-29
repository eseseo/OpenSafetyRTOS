/* SPDX-License-Identifier: Apache-2.0 */
/* Invalid API inputs, isolated from the running application. Each case
 * terminates at the original configASSERT. No return into damaged state. */
#define MPU_WRAPPERS_INCLUDED_FROM_API_FILE
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "event_groups.h"
#include "timers.h"
#include "stream_buffer.h"
#include "mpu_prototypes.h"

int main(void);
void __real_osr_boot_test_fail(void) __attribute__((noreturn));
void __wrap_osr_boot_test_fail(void) __attribute__((noreturn));
void osr_vendor_pass(void) __attribute__((noreturn));
static volatile BaseType_t armed;
static unsigned scheduled;
static EventGroupHandle_t events;
static volatile uint8_t *notification;
static ListItem_t *event_item;
void osr_vendor_irq(void);
static StackType_t stack[256] __attribute__((aligned(1024)));
static StaticTask_t tcb;

void __wrap_osr_boot_test_fail(void)
{
    unsigned ipsr;
    __asm__ volatile("mrs %0, ipsr" : "=r"(ipsr));
    const unsigned expected = (scheduled == 8233 || scheduled == 8367) ? 25U : 0U;
    if (armed && ipsr == expected)
    {
        armed = pdFALSE;
        /* Recover the Thumb call site, not the vector or the failure sink. */
        uintptr_t pc = ((uintptr_t)__builtin_return_address(0) & ~(uintptr_t)1) - 2U;
        char witness[] = "ASSERT_PC:00000000\n";
        for (unsigned i = 18U; i > 10U; --i)
        {
            witness[i - 1U] = "0123456789abcdef"[pc & 15U];
            pc >>= 4U;
        }
        register unsigned code __asm__("r0") = 4;
        register char *text __asm__("r1") = witness;
        __asm__ volatile("bkpt 0xab" : "+r"(code) : "r"(text) : "memory");
        osr_vendor_pass();
    }
    __real_osr_boot_test_fail();
}

static void unused(void *arg)
{
    (void)arg;
    __real_osr_boot_test_fail();
}

static unsigned selection(void)
{
    char arg[16] = {0};
    uintptr_t args[] = {(uintptr_t)arg, sizeof(arg)};
    register uintptr_t op __asm__("r0") = 0x15; /* SYS_GET_CMDLINE */
    register void *buf __asm__("r1") = args;
    __asm__ volatile("bkpt 0xab" : "+r"(op) : "r"(buf) : "memory");
    unsigned id = 0;
    for (unsigned i = 0; i < sizeof(arg) && arg[i] >= '0' && arg[i] <= '9'; ++i)
    {
        id = 10U * id + (unsigned)(arg[i] - '0');
    }
    return op == 0 ? id : 0;
}

static QueueHandle_t target;
static TaskHandle_t waiter;
static uint8_t byte;

static void high_priority(void *arg)
{
    (void)arg;
    notification = osr_test_notification;
    event_item = osr_test_event;
    if (scheduled == 1319 || scheduled == 1360 || scheduled == 1490 || scheduled == 2120)
    {
        taskENTER_CRITICAL();
        if (*osr_test_rx != -1 || *osr_test_tx != -1 || *osr_test_count != 4)
        {
            __real_osr_boot_test_fail();
        }
        if (scheduled == 1360)
        {
            /* A zero-size queue with a false mutex tag and an owner. */
            *osr_test_head = NULL;
            *osr_test_holder = waiter;
        }
        else
        {
            /* Dual fault. Reaching the signed counter guard also requires
             * an impossible task count in this four-task profile. */
            *osr_test_count = 128;
            if (scheduled == 2120) { *osr_test_rx = INT8_MAX; }
            else { *osr_test_tx = INT8_MAX; }
        }
        armed = pdTRUE;
        switch (scheduled)
        {
        case 1319: xQueueSendFromISR(target, &byte, NULL); break;
        case 1360: xQueueGiveFromISR(target, NULL); break;
        case 1490: xQueueGiveFromISR(target, NULL); break;
        case 2120: xQueueReceiveFromISR(target, &byte, NULL); break;
        default: break;
        }
    }
    else if (scheduled == 669)
    {
        (void)xEventGroupWaitBits(events, 1, pdTRUE, pdTRUE, portMAX_DELAY);
    }
    else if (scheduled == 4860)
    {
        vTaskDelay(1000);
    }
    else if (scheduled == 2264)
    {
        (void)xQueueSend(target, &byte, portMAX_DELAY);
    }
    else if (scheduled == 2265 || scheduled == 5273 || scheduled == 8094 || scheduled == 8233 || scheduled == 8367)
    {
        (void)xQueueReceive(target, &byte, portMAX_DELAY);
    }
    else
    {
        vTaskDelay(2);
        armed = pdTRUE;
        switch (scheduled)
        {
        case 3317: vTaskSuspendAll(); vTaskSuspend(NULL); break;
        case 8079: xTaskNotify(waiter, 0, (eNotifyAction)9); break;
        case 8222: xTaskNotifyFromISR(waiter, 0, (eNotifyAction)9, NULL); break;
        default: break;
        }
    }
    __real_osr_boot_test_fail();
}

void osr_vendor_irq(void)
{
    switch (scheduled)
    {
    case 8233: xTaskNotifyFromISR(waiter, 1, eSetBits, NULL); break;
    case 8367: vTaskNotifyGiveFromISR(waiter, NULL); break;
    default: break;
    }
    __real_osr_boot_test_fail();
}

static void low_priority(void *arg)
{
    (void)arg;
    if (scheduled == 3317 || scheduled == 8079 || scheduled == 8222)
    {
        for (;;) { taskYIELD(); }
    }
    if (eTaskGetState(waiter) != eBlocked) { __real_osr_boot_test_fail(); }
    if (scheduled == 8094 || scheduled == 8233 || scheduled == 8367)
    {
        /* V11.3.1 tasks.c:114. A queue waiter cannot also await a notification. */
        if (!notification || *notification != 0 || !event_item || !event_item->pxContainer)
        {
            __real_osr_boot_test_fail();
        }
        *notification = 1;
        if (*notification != 1) { __real_osr_boot_test_fail(); }
        if (scheduled != 8094)
        {
            *(volatile uint8_t *)0xe000e409UL = 0xa0;
            *(volatile uint32_t *)0xe000e100UL = 1U << 9;
            armed = pdTRUE;
            *(volatile uint32_t *)0xe000e200UL = 1U << 9;
            __asm__ volatile("dsb\n isb" ::: "memory");
            __real_osr_boot_test_fail();
        }
    }
    taskENTER_CRITICAL();
    armed = pdTRUE;
    switch (scheduled)
    {
    case 669:
    {
        List_t *list = event_item->pxContainer;
        if (!list || list->uxNumberOfItems != 1 || list->xListEnd.pxNext != event_item)
        {
            __real_osr_boot_test_fail();
        }
        list->xListEnd.pxNext = (ListItem_t *)&list->xListEnd;
        vEventGroupDelete(events);
        break;
    }
    case 4860:
        /* Seed a rollover with a live waiter still in the old delay list. */
        *osr_test_tick = portMAX_DELAY;
        (void)xTaskIncrementTick();
        break;
    case 5273:
        if ((*osr_test_ready & 4U) != 0) { __real_osr_boot_test_fail(); }
        *osr_test_ready |= 4U;
        vTaskSwitchContext();
        break;
    case 8094: xTaskNotifyGive(waiter); break;
    case 2264: vQueueDelete(target); break;
    case 2265: vQueueDelete(target); break;
    default: break;
    }
    __real_osr_boot_test_fail();
}

static void scheduler_guard(unsigned id)
{
    static StaticTask_t other;
    static StackType_t other_stack[256] __attribute__((aligned(1024)));
    static StaticQueue_t control;
    static uint8_t storage;
    /* An unprivileged static task gets self access at creation. Keep it
     * suspended so the guard's caller is the only task under test. */
    static StaticTask_t parked;
    static StackType_t parked_stack[128] __attribute__((aligned(512)));
    if (!MPU_xTaskCreateStatic(unused, "parked", 128, NULL, 0, parked_stack, &parked))
    {
        __real_osr_boot_test_fail();
    }
    vTaskSuspend(NULL);
    scheduled = id;
    static StaticEventGroup_t control_bits;
    events = xEventGroupCreateStatic(&control_bits);
    if (id == 1360 || id == 1490) { target = xQueueCreateStatic(1, 0, NULL, &control); }
    else { target = xQueueCreateStatic(1, 1, &storage, &control); }
    if (id == 2120 && !xQueueSend(target, &byte, 0)) { __real_osr_boot_test_fail(); }
    if (id == 2264 && !xQueueSend(target, &byte, 0)) { __real_osr_boot_test_fail(); }
    waiter = xTaskCreateStatic(high_priority, "waiter", 256, NULL, portPRIVILEGE_BIT | 2, stack, &tcb);
    if (!waiter || !xTaskCreateStatic(low_priority, "other", 256, NULL, portPRIVILEGE_BIT | 1,
                                     other_stack, &other)) { __real_osr_boot_test_fail(); }
    vTaskStartScheduler();
    __real_osr_boot_test_fail();
}

int main(void)
{
    static StaticQueue_t qs, ss, scratch;
    static StaticEventGroup_t es;
    StaticEventGroup_t *eb;
    StaticQueue_t *qb;
    StaticTask_t *tb;
    StackType_t *sb;
    uint8_t data[2] = {0};
    uint8_t out;
    TimeOut_t timeout;
    TickType_t ticks = 1;
    TaskParameters_t params = { .pvTaskCode = unused, .pcName = "guard", .usStackDepth = 256,
                                .puxStackBuffer = stack, .pxTaskBuffer = &tcb };
    List_t list;
    ListItem_t item = {0};
    vListInitialise(&list);
    vListInitialiseItem(&item);
    vListInsertEnd(&list, &item);
    const unsigned id = selection();
    if (id == 1319 || id == 1360 || id == 1490 || id == 2120 ||
        id == 2264 || id == 2265 || id == 3317 || id == 8079 || id == 8222 ||
        id == 669 || id == 4860 || id == 5273 || id == 8094 || id == 8233 || id == 8367)
    {
        scheduler_guard(id);
    }
    EventGroupHandle_t eg = xEventGroupCreateStatic(&es);
    QueueHandle_t q = xQueueCreateStatic(2, 1, data, &qs);
    QueueHandle_t sem = xQueueCreateStatic(1, 0, NULL, &ss);
    if (!eg || !q || !sem) { return 1; }
    armed = pdTRUE;
    switch (id)
    {
    /* event_groups.c */
    case 93: xEventGroupCreateStatic(NULL); break;
    case 197: xEventGroupSync(eg, 1, 0x80000000U, 0); break;
    case 198: xEventGroupSync(eg, 1, 0, 0); break;
    case 327: xEventGroupWaitBits(NULL, 1, 0, 0, 0); break;
    case 328: xEventGroupWaitBits(eg, 0x80000000U, 0, 0, 0); break;
    case 329: xEventGroupWaitBits(eg, 0, 0, 0, 0); break;
    case 482: xEventGroupClearBits(NULL, 1); break;
    case 483: xEventGroupClearBits(eg, 0x80000000U); break;
    case 562: xEventGroupSetBits(NULL, 1); break;
    case 563: xEventGroupSetBits(eg, 0x80000000U); break;
    case 657: vEventGroupDelete(NULL); break;
    case 709: xEventGroupGetStaticBuffer(NULL, &eb); break;
    case 710: xEventGroupGetStaticBuffer(eg, NULL); break;
    /* queue.c. Suffix 1/2/3 distinguishes several terms at one line. */
    case 311: xQueueGenericReset(NULL, 0); break;
    /* Zeroed control block models a lost length. No list is accessed
     * before xQueueGenericReset rejects the invalid dimensions. */
    case 314: xQueueGenericReset((QueueHandle_t)&scratch, pdFALSE); break;
    case 316: xQueueCreateStatic(2, UINT32_MAX, data, &scratch); break;
    case 388: xQueueCreateStatic(1, 1, data, NULL); break;
    case 3901: xQueueCreateStatic(0, 1, data, &scratch); break;
    case 3902: xQueueCreateStatic(1, 0, data, &scratch); break;
    case 3903: xQueueCreateStatic(1, 1, NULL, &scratch); break;
    case 455: xQueueGenericGetStaticBuffers(NULL, NULL, &qb); break;
    case 456: xQueueGenericGetStaticBuffers(q, NULL, NULL); break;
    case 960: xQueueSend(NULL, data, 0); break;
    case 961: xQueueSend(q, NULL, 0); break;
    case 962: xQueueOverwrite(q, data); break;
    case 11781: xQueueSendFromISR(NULL, data, NULL); break;
    case 11782: xQueueSendFromISR(q, NULL, NULL); break;
    case 1179: xQueueOverwriteFromISR(q, data, NULL); break;
    case 13551: xQueueGiveFromISR(NULL, NULL); break;
    case 13552: xQueueGiveFromISR(q, NULL); break;
    case 1520: xQueueReceive(NULL, &out, 0); break;
    case 1524: xQueueReceive(q, NULL, 0); break;
    case 1673: xQueueSemaphoreTake(NULL, 0); break;
    case 1677: xQueueSemaphoreTake(q, 0); break;
    case 18971: xQueuePeek(NULL, &out, 0); break;
    case 18972: xQueuePeek(q, NULL, 0); break;
    case 2049: xQueueReceiveFromISR(NULL, &out, NULL); break;
    case 2050: xQueueReceiveFromISR(q, NULL, NULL); break;
    case 21491: xQueuePeekFromISR(NULL, &out); break;
    case 21492: xQueuePeekFromISR(q, NULL); break;
    case 21493: xQueuePeekFromISR(sem, NULL); break;
    case 2150: xQueuePeekFromISR(sem, &out); break;
    case 2206: uxQueueMessagesWaiting(NULL); break;
    case 2227: uxQueueSpacesAvailable(NULL); break;
    case 2248: uxQueueMessagesWaitingFromISR(NULL); break;
    case 2263: vQueueDelete(NULL); break;
    case 2647: xQueueIsQueueEmptyFromISR(NULL); break;
    case 2692: xQueueIsQueueFullFromISR(NULL); break;
    /* tasks.c */
    case 1276: xTaskCreateStatic(unused, "a", 256, NULL, 1, NULL, &tcb); break;
    case 1277: xTaskCreateStatic(unused, "a", 256, NULL, 1, stack, NULL); break;
    case 1401: params.puxStackBuffer = NULL; xTaskCreateRestrictedStatic(&params, NULL); break;
    case 1402: xTaskCreateRestrictedStatic(&(TaskParameters_t){ .puxStackBuffer = stack }, NULL); break;
    case 1448: xTaskCreateRestrictedStatic(NULL, NULL); break;
    case 1903: xTaskCreateStatic(unused, "a", 256, NULL, configMAX_PRIORITIES, stack, &tcb); break;
    case 2517: vTaskSuspendAll(); vTaskDelay(1); break;
    case 2567: eTaskGetState(NULL); break;
    case 3208: vTaskSuspend(NULL); break;
    case 3437: vTaskResume(NULL); break;
    case 3499: xTaskResumeFromISR(NULL); break;
    case 4086: xTaskResumeAll(); break;
    case 4288: pcTaskGetName(NULL); break;
    case 4447: xTaskGetStaticBuffers(NULL, NULL, &tb); break;
    case 4448: xTaskGetStaticBuffers(NULL, &sb, NULL); break;
    case 4451: xTaskGetStaticBuffers(NULL, &sb, &tb); break;
    case 4715: vTaskSuspendAll(); xTaskCatchUpTicks(1); break;
    case 5407: vTaskPlaceOnEventList(NULL, 1); break;
    case 5437: vTaskPlaceOnUnorderedEventList(NULL, 0, 1); break;
    case 5441: vTaskPlaceOnUnorderedEventList(&list, 0, 1); break;
    case 5524: xTaskRemoveFromEventList(&list); break;
    case 5602: vTaskRemoveFromUnorderedEventList(&item, 0); break;
    case 5613: vTaskSuspendAll(); vTaskRemoveFromUnorderedEventList(&item, 0); break;
    case 5669: vTaskSetTimeOutState(NULL); break;
    case 5700: xTaskCheckForTimeOut(NULL, &ticks); break;
    case 5701: xTaskCheckForTimeOut(&timeout, NULL); break;
    case 6165: vTaskAllocateMPURegions(NULL, NULL); break;
    case 7806: ulTaskGenericNotifyTake(1, 0, 0); break;
    case 7909: xTaskGenericNotifyWait(1, 0, 0, NULL, 0); break;
    case 8025: xTaskGenericNotify(NULL, 1, 0, eNoAction, NULL); break;
    case 8026: xTaskGenericNotify(NULL, 0, 0, eNoAction, NULL); break;
    case 8147: xTaskGenericNotifyFromISR(NULL, 0, 0, eNoAction, NULL, NULL); break;
    case 8148: xTaskGenericNotifyFromISR((TaskHandle_t)&tcb, 1, 0, eNoAction, NULL, NULL); break;
    case 8325: vTaskGenericNotifyGiveFromISR(NULL, 0, NULL); break;
    case 8326: vTaskGenericNotifyGiveFromISR((TaskHandle_t)&tcb, 1, NULL); break;
    case 8455: xTaskGenericNotifyStateClear(NULL, 1); break;
    case 8460: xTaskGenericNotifyStateClear(NULL, 0); break;
    case 8495: ulTaskGenericNotifyValueClear(NULL, 1, 0); break;
    case 8500: ulTaskGenericNotifyValueClear(NULL, 0, 0); break;
    case 8813: xTaskGetMPUSettings(NULL); break;
    default: break;
    }
    armed = pdFALSE;
    return 1;
}
