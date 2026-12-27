/* SPDX-License-Identifier: Apache-2.0 */
/* Boot a fresh static object pool for each syscall family. */
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "event_groups.h"

#include "kernel_cases.h"
#include "mpu_monitor.h"

#if configENABLE_ACCESS_CONTROL_LIST != 1 || configUSE_MPU_WRAPPERS_V1 != 0
#error "Kernel object tests require MPU wrappers v2 and ACL enforcement"
#endif

#define CHECK(x) do { if (!(x)) { osr_boot_test_fail(); } } while (0)

void *osr_kernel_create(void)
{
#ifdef OSR_KERNEL_QUEUE
    static StaticQueue_t queue;
    static uint8_t storage[2U * sizeof(uint32_t)];
    return xQueueCreateStatic(2U, sizeof(uint32_t), storage, &queue);
#elif defined(OSR_KERNEL_SEMAPHORE)
    static StaticSemaphore_t sem;
    return xSemaphoreCreateBinaryStatic(&sem);
#else
    static StaticEventGroup_t group;
    return xEventGroupCreateStatic(&group);
#endif
}

static void check_unprivileged(void)
{
    uint32_t control;
    __asm__ volatile("mrs %0, control" : "=r"(control));
    CHECK((control & 1U) != 0U);
}

static void check_services(void *object)
{
    const TaskHandle_t self = xTaskGetCurrentTaskHandle();
    CHECK(self != NULL && eTaskGetState(self) == eRunning);
    CHECK(uxTaskGetNumberOfTasks() == 4U);
    CHECK(ulTaskNotifyTake(pdTRUE, 0U) == 2U);
    CHECK(ulTaskNotifyTake(pdTRUE, 0U) == 0U);
    CHECK(xTaskNotify(self, 7U, eSetBits) == pdPASS);
    CHECK(ulTaskNotifyValueClear(NULL, 1U) == 7U);
    uint32_t bits = 0U;
    CHECK(xTaskNotifyWait(0U, UINT32_MAX, &bits, 0U) == pdTRUE && bits == 6U);
    CHECK(xTaskNotifyWait(0U, 0U, &bits, 0U) == pdFALSE);
    CHECK(xTaskNotifyGive(self) == pdPASS);
    CHECK(xTaskNotifyStateClear(self) == pdTRUE);
    CHECK(xTaskNotifyStateClear(NULL) == pdFALSE);
    CHECK(ulTaskNotifyValueClear(self, UINT32_MAX) == 1U);
    TimeOut_t timeout;
    TickType_t remaining = 0U;
    vTaskSetTimeOutState(&timeout);
    CHECK(xTaskCheckForTimeOut(&timeout, &remaining) == pdTRUE);
    const TickType_t before = xTaskGetTickCount();
    vTaskDelay(1U);
    CHECK((xTaskGetTickCount() - before) >= 1U);
#ifdef OSR_KERNEL_QUEUE
    QueueHandle_t q = object;
    uint32_t a = 12U, b = 34U, value = 0U;
    CHECK(xQueueReceive(q, &value, 0U) == errQUEUE_EMPTY);
    CHECK(xQueueSend(q, &a, 0U) == pdPASS);
    CHECK(xQueueSendToFront(q, &b, 0U) == pdPASS);
    CHECK(xQueueSend(q, &b, 0U) == errQUEUE_FULL);
    CHECK(uxQueueSpacesAvailable(q) == 0U && uxQueueMessagesWaiting(q) == 2U);
    CHECK(xQueuePeek(q, &value, 0U) == pdPASS && value == b);
    CHECK(xQueueReceive(q, &value, 0U) == pdPASS && value == b);
    CHECK(xQueueReceive(q, &value, 0U) == pdPASS && value == a);
    CHECK(uxQueueSpacesAvailable(q) == 2U && uxQueueMessagesWaiting(q) == 0U);
#elif defined(OSR_KERNEL_SEMAPHORE)
    SemaphoreHandle_t sem = object;
    CHECK(xSemaphoreTake(sem, 0U) == pdFAIL);
    CHECK(xSemaphoreGive(sem) == pdPASS);
    CHECK(xSemaphoreGive(sem) == pdFAIL);
    CHECK(xSemaphoreTake(sem, 0U) == pdPASS);
    CHECK(xSemaphoreTake(sem, 1U) == pdFAIL);
#else
    EventGroupHandle_t group = object;
    CHECK(xEventGroupWaitBits(group, 3U, pdFALSE, pdTRUE, 0U) == 0U);
    CHECK(xEventGroupSetBits(group, 1U) == 1U);
    CHECK(xEventGroupWaitBits(group, 3U, pdFALSE, pdFALSE, 0U) == 1U);
    CHECK(xEventGroupSync(group, 2U, 3U, 0U) == 3U);
    CHECK(xEventGroupGetBits(group) == 0U);
    CHECK(xEventGroupSetBits(group, 3U) == 3U);
    CHECK(xEventGroupClearBits(group, 1U) == 3U);
    CHECK(xEventGroupWaitBits(group, 2U, pdTRUE, pdTRUE, 0U) == 2U);
    CHECK(xEventGroupGetBits(group) == 0U);
#endif
}

/* Both handles remain in privileged memory. Never trust the shared copy
 * supplied to the probe as the authority for a resume or an ACL grant. */
static TaskHandle_t verifier_handle;
static TaskHandle_t probe_task;
static volatile unsigned witnessed;

static void witness(void *argument)
{
    (void)argument;
    for (;;)
    {
        if (eTaskGetState(verifier_handle) == eSuspended &&
            eTaskGetState(probe_task) == eSuspended)
        {
            witnessed++;
            vTaskResume(verifier_handle);
        }
        vTaskDelay(1U);
    }
}

void osr_kernel_create_witness(void)
{
    static StaticTask_t tcb;
    static StackType_t stack[128] __attribute__((aligned(512)));
    CHECK(xTaskCreateStatic(witness, "witness", 128U, NULL, portPRIVILEGE_BIT,
                            stack, &tcb) != NULL);
    CHECK(mps2_mpu_register_task(&tcb, stack, 128U, NULL, NULL, 0U, 0U));
}

/* Use a nonempty object so that an ordinary empty read cannot pass as denial. */
static void seed_object(void *object)
{
#ifdef OSR_KERNEL_QUEUE
    const uint32_t token = 42U;
    CHECK(xQueueSend((QueueHandle_t)object, &token, 0U) == pdPASS);
#elif defined(OSR_KERNEL_SEMAPHORE)
    CHECK(xSemaphoreGive((SemaphoreHandle_t)object) == pdPASS);
#else
    CHECK(xEventGroupSetBits((EventGroupHandle_t)object, 1U) == 1U);
#endif
}

static void check_denied(void *object)
{
#ifdef OSR_KERNEL_QUEUE
    uint32_t value = 99U;
    QueueHandle_t q = object;
    CHECK(uxQueueMessagesWaiting(q) == 0U && uxQueueSpacesAvailable(q) == 0U);
    CHECK(xQueuePeek(q, &value, 0U) == pdFAIL && value == 99U);
    CHECK(xQueueReceive(q, &value, 0U) == pdFAIL && value == 99U);
    CHECK(xQueueSend(q, &value, 0U) == pdFAIL);
#elif defined(OSR_KERNEL_SEMAPHORE)
    CHECK(xSemaphoreTake((SemaphoreHandle_t)object, 0U) == pdFAIL);
#else
    EventGroupHandle_t group = object;
    CHECK(xEventGroupWaitBits(group, 1U, pdTRUE, pdTRUE, 0) == 0U);
    CHECK(xEventGroupSync(group, 2U, 3U, 0) == 0U);
    CHECK(xEventGroupGetBits(group) == 0U);
    CHECK(xEventGroupClearBits(group, 1U) == 0U);
    CHECK(xEventGroupSetBits(group, 2U) == 0U);
#endif
}

static void verify_unchanged(void *object)
{
#ifdef OSR_KERNEL_QUEUE
    uint32_t value = 0U;
    QueueHandle_t q = object;
    CHECK(uxQueueMessagesWaiting(q) == 1U);
    CHECK(xQueueReceive(q, &value, 0U) == pdPASS && value == 42U);
#elif defined(OSR_KERNEL_SEMAPHORE)
    CHECK(xSemaphoreTake((SemaphoreHandle_t)object, 0U) == pdPASS);
#else
    CHECK(xEventGroupClearBits((EventGroupHandle_t)object, 1U) == 1U);
#endif
}

void osr_kernel_probe(void *object, volatile uint32_t *progress, TaskHandle_t verifier)
{
    CHECK(verifier != NULL && verifier != xTaskGetCurrentTaskHandle());
    for (uint32_t phase = 1U; phase <= 3U; ++phase)
    {
        check_unprivileged();
        if (phase == 2U)
        {
            CHECK(osr_denied_buffers(object));
            check_services(object);
        }
        else
        {
            check_denied(object);
        }
        CHECK(eTaskGetState(verifier) == eInvalid);
        CHECK(!xTaskNotifyStateClear(verifier));
        CHECK(!ulTaskNotifyValueClear(verifier, UINT32_MAX));
        vTaskSuspend(verifier);
        CHECK(xTaskNotifyGive(verifier) == pdFAIL);
        vTaskResume(verifier);
        check_unprivileged();
        *progress = phase;
        vTaskSuspend(NULL);
    }
    osr_boot_test_fail();
}

void osr_kernel_verify(TaskHandle_t probe, volatile const uint32_t *progress, void *object, safety_ss_t *state)
{
    verifier_handle = xTaskGetCurrentTaskHandle();
    CHECK(verifier_handle != NULL && verifier_handle != probe);
    CHECK(!mps2_acl_set(state, probe, true)); /* Ready target. */
    probe_task = probe;
    vTaskSuspend(probe);
    CHECK(xTaskNotifyGive(verifier_handle) == pdPASS);
    CHECK(xTaskNotifyGive(verifier_handle) == pdPASS);
    check_services(object);
    for (uint32_t phase = 1U; phase <= 3U; ++phase)
    {
        if (phase == 2U)
        {
            CHECK(mps2_acl_set(state, probe, true));
            CHECK(xTaskNotifyGive(probe) == pdPASS);
            CHECK(xTaskNotifyGive(probe) == pdPASS);
        }
        else
        {
            if (phase == 3U)
            {
                CHECK(mps2_acl_set(state, probe, false));
            }
            seed_object(object);
        }
        /* The thread-mode test must sample atomically like IRQ8. */
        taskENTER_CRITICAL();
        CHECK(mps2_mpu_monitor_check(state, phase) == SAFETY_OK);
        taskEXIT_CRITICAL();
        vTaskResume(probe);
        vTaskSuspend(NULL);
        /* An unauthorized resume would preempt the probe before the witness
         * could observe both tasks suspended. */
        CHECK(witnessed == phase && *progress == phase && eTaskGetState(probe) == eSuspended);
        CHECK(ulTaskNotifyTake(pdTRUE, 0U) == 0U);
        if (phase != 2U)
        {
            verify_unchanged(object);
        }
    }
}
