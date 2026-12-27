/* SPDX-License-Identifier: Apache-2.0 */
/* Use the syscall entry prototypes directly from a QM task. */
#define MPU_WRAPPERS_INCLUDED_FROM_API_FILE
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "timers.h"
#include "event_groups.h"
#include "stream_buffer.h"
#include "mpu_prototypes.h"
#include "kernel_cases.h"

BaseType_t osr_denied_buffers(void *object)
{
    /* Outside the calling QM task's MPU map. */
    static TimeOut_t private_timeout;
    static uint32_t private_word;
    static TickType_t private_ticks;
    static xTaskGenericNotifyParams_t notify;
    static xTaskGenericNotifyWaitParams_t wait;
    static xEventGroupWaitBitsParams_t bits;
    TimeOut_t timeout;
    TickType_t ticks = 1;
    MPU_vTaskSetTimeOutState(&private_timeout);
    MPU_vTaskSetTimeOutState(&timeout);
    (void)MPU_xTaskCheckForTimeOut(&private_timeout, &ticks);
    (void)MPU_xTaskCheckForTimeOut(&timeout, &private_ticks);
    (void)object;
    return !MPU_xTaskGenericNotifyEntry(&notify) &&
           !MPU_xTaskGenericNotifyWaitEntry(&wait) &&
           !MPU_xEventGroupWaitBitsEntry(&bits) &&
#ifdef OSR_KERNEL_QUEUE
           !MPU_xQueueGenericSend(object, &private_word, 0, queueSEND_TO_BACK) &&
           !MPU_xQueueReceive(object, &private_word, 0) &&
           !MPU_xQueuePeek(object, &private_word, 0) &&
#endif
           !MPU_xTaskGenericNotify(MPU_xTaskGetCurrentTaskHandle(), 0, 1, eSetBits, &private_word) &&
           !MPU_xTaskGenericNotifyWait(0, 0, 0, &private_word, 0);
}
