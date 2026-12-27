/* SPDX-License-Identifier: Apache-2.0 */
#ifndef MPS2_MPU_MONITOR_H
#define MPS2_MPU_MONITOR_H

#include "FreeRTOS.h"
#include "task.h"
#include "safety/safe_state.h"

/* Register each static task before scheduler start, including idle. Supply
 * the original creation parameters. Privileged tasks use NULL regions,
 * NULL self and zero IPC. Restricted tasks use the external handle returned
 * by xTaskCreateRestrictedStatic and one optional IPC pool ID (0 = none). */
bool mps2_mpu_register_task(const StaticTask_t *tcb, StackType_t *stack,
                            configSTACK_DEPTH_TYPE depth, const MemoryRegion_t *regions,
                            TaskHandle_t self, uint32_t ipc_id, UBaseType_t priority);

/* Privileged single writer, suspended target only. A failed integrity
 * check requests Level 3. Never refresh the reference from a live ACL. */
bool mps2_acl_set(safety_ss_t *state, TaskHandle_t target, bool grant) PRIVILEGED_FUNCTION;

#ifdef OSR_TEST_SCHEDULER
void osr_scheduler_inject(void);
#endif
#ifdef OSR_TEST_MPU_MATRIX
void osr_toggle_priority(void);
void osr_toggle_bitmap(void);
#endif
#ifdef OSR_TEST_ACL_FAULT
volatile uint32_t *osr_acl_fault_word(void);
#endif

#ifdef OSR_TEST_SAVED_MPU
bool mps2_corrupt_saved_stack(const StaticTask_t *storage);
#endif

/* Capture the trusted AN386 FreeRTOS static map before releasing QM. */
bool mps2_mpu_monitor_init(void);

/* Run from the highest-priority safety ISR. SAFETY_ERR_MPU_TRANSITION
 * means a scheduler transition interrupted the sample. Withhold the watchdog checkpoint
 * and retry on the next tick. Two consecutive deferrals request reset.
 * A repaired mismatch returns SAFETY_ERR_INTEGRITY. A fatal mismatch
 * requests reset and returns SAFETY_ERR_STATE if reset returns. */
safety_status_t mps2_mpu_monitor_check(safety_ss_t *state, uint32_t now_ms);
uint32_t mps2_mpu_fault_count(uint32_t region);
#ifdef OSR_TEST_MPU_MATRIX
void osr_set_mpu_type(uint32_t value);
void osr_set_registration_counts(uint32_t registered, uint32_t observed);
void osr_before_mpu_read(void);
#endif
#if defined(OSR_TEST_MPU_STUCK) || defined(OSR_TEST_MPU_MATRIX)
void osr_mpu_after_write(uint32_t slot);
#endif

#endif
