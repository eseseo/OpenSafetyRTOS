/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OSR_QEMU_FREERTOS_CONFIG_H
#define OSR_QEMU_FREERTOS_CONFIG_H

#define configCPU_CLOCK_HZ                       25000000UL
#define configTICK_RATE_HZ                       1000U
#define configTICK_TYPE_WIDTH_IN_BITS            TICK_TYPE_WIDTH_32_BITS
#define configMAX_PRIORITIES                     3U
#define configMINIMAL_STACK_SIZE                 128U
#define configMAX_TASK_NAME_LEN                  8U

#define configUSE_PREEMPTION                     1
#define configUSE_IDLE_HOOK                      0
#define configUSE_TICK_HOOK                      0
#define configUSE_TIMERS                         0
/* The AN386 profile uses the safety mailbox exclusively. */
#define configUSE_STREAM_BUFFERS                 0
#define configUSE_TRACE_FACILITY                 0
#define configQUEUE_REGISTRY_SIZE                0
#define configSUPPORT_STATIC_ALLOCATION          1
#define configSUPPORT_DYNAMIC_ALLOCATION         0

#define configENABLE_MPU                         1
#define configENABLE_ACCESS_CONTROL_LIST         1
#define configUSE_MPU_WRAPPERS_V1                0
#define configENFORCE_SYSTEM_CALLS_FROM_KERNEL_ONLY 1
#define configSYSTEM_CALL_STACK_SIZE             128U
#define configPROTECTED_KERNEL_OBJECT_POOL_SIZE  4
#define configMAX_SYSCALL_INTERRUPT_PRIORITY     0x80U

#define INCLUDE_vTaskSuspend                     1
#define INCLUDE_eTaskGetState                    1
#define INCLUDE_vTaskDelay                       1

struct tskTaskControlBlock;
struct xLIST_ITEM;
struct xLIST;
void mps2_task_created(struct tskTaskControlBlock *task, volatile unsigned long *priority,
                       struct xLIST_ITEM *item, struct xLIST *ready, struct xLIST *delay1,
                       struct xLIST *delay2, struct xLIST *suspended, volatile unsigned long *bitmap,
                       volatile unsigned long *total, volatile unsigned long *paused);
/* Expanded inside the pinned single-core tasks.c, where the TCB is complete. */
#ifdef OSR_VENDOR_TICK
extern volatile uint32_t *osr_test_tick;
extern volatile unsigned long *osr_test_ready, *osr_test_count;
extern volatile int8_t *osr_test_rx, *osr_test_tx;
extern int8_t **osr_test_head;
extern struct tskTaskControlBlock **osr_test_holder;
/* Only the last statically created queue is targeted by these fixtures. */
#define traceQUEUE_CREATE(q) do { \
    osr_test_rx = &(q)->cRxLock; \
    osr_test_tx = &(q)->cTxLock; \
    osr_test_head = &(q)->pcHead; \
    osr_test_holder = &(q)->u.xSemaphore.xMutexHolder; \
} while (0)
extern volatile uint8_t *osr_test_notification;
extern struct xLIST_ITEM *osr_test_event, *osr_test_state;
#define traceTASK_SWITCHED_IN() do { \
    osr_test_tick = &xTickCount; \
    osr_test_count = &uxCurrentNumberOfTasks; \
    osr_test_ready = &uxTopReadyPriority; \
    osr_test_notification = &pxCurrentTCB->ucNotifyState[0]; \
    osr_test_state = &pxCurrentTCB->xStateListItem; \
    osr_test_event = &pxCurrentTCB->xEventListItem; \
} while (0)
#endif
#define traceTASK_CREATE(task) mps2_task_created((task), &(task)->uxPriority, \
    &(task)->xStateListItem, pxReadyTasksLists, &xDelayedTaskList1, &xDelayedTaskList2, \
    &xSuspendedTaskList, &uxTopReadyPriority, &uxCurrentNumberOfTasks, &uxSchedulerSuspended)

void osr_boot_test_fail(void) __attribute__((noreturn));
#define configASSERT(condition) do { if (!(condition)) { osr_boot_test_fail(); } } while (0)

#endif
