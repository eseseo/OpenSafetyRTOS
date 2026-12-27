/* SPDX-License-Identifier: Apache-2.0 */
#ifndef MPS2_MPU_MONITOR_H
#define MPS2_MPU_MONITOR_H

#include "FreeRTOS.h"
#include "task.h"
#include "safety/safe_state.h"

/* Register each static task before scheduler start, including idle. Supply
 * the original creation parameters. NULL regions denote a privileged task. */
bool mps2_mpu_register_task(const StaticTask_t *tcb, StackType_t *stack,
                            configSTACK_DEPTH_TYPE depth, const MemoryRegion_t *regions);

#ifdef OSR_TEST_SAVED_MPU
bool mps2_corrupt_saved_stack(const StaticTask_t *storage);
#endif

/* Capture the trusted AN386 FreeRTOS static map before releasing QM. */
bool mps2_mpu_monitor_init(void);

/* Run from the highest-priority safety ISR. SAFETY_ERR_MPU_TRANSITION
 * means PendSV interrupted the sample. Withhold the watchdog checkpoint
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
