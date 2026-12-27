/* SPDX-License-Identifier: Apache-2.0 */
/* Boot a fresh static object pool for each syscall family. */
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "event_groups.h"
#include "kernel_cases.h"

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
    CHECK(uxTaskGetNumberOfTasks() == 3U);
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

void osr_kernel_probe(void *object, volatile uint32_t *progress, TaskHandle_t verifier)
{
    check_unprivileged();
    check_services(object);
    check_unprivileged();
    *progress = 1U;
    CHECK(eTaskGetState(verifier) == eSuspended);
    vTaskResume(verifier);
    vTaskSuspend(NULL);
    check_unprivileged();
    *progress = 2U;
    vTaskSuspend(NULL);
    osr_boot_test_fail();
}

void osr_kernel_verify(TaskHandle_t probe, volatile const uint32_t *progress, void *object)
{
    const TaskHandle_t self = xTaskGetCurrentTaskHandle();
    vTaskSuspend(probe);
    CHECK(xTaskNotifyGive(self) == pdPASS);
    CHECK(xTaskNotifyGive(self) == pdPASS);
    check_services(object);
    CHECK(xTaskNotifyGive(probe) == pdPASS);
    CHECK(xTaskNotifyGive(probe) == pdPASS);
    vTaskResume(probe);
    vTaskSuspend(NULL);
    vTaskDelay(2U);
    CHECK(*progress == 1U && eTaskGetState(probe) == eSuspended);
    vTaskResume(probe);
    vTaskDelay(10U);
    CHECK(*progress == 2U && eTaskGetState(probe) == eSuspended);
}
