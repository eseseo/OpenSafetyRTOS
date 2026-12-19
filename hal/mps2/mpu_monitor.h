/* SPDX-License-Identifier: Apache-2.0 */
#ifndef MPS2_MPU_MONITOR_H
#define MPS2_MPU_MONITOR_H

#include "safety/safe_state.h"

/* Capture the trusted AN386 FreeRTOS static map before releasing QM. */
bool mps2_mpu_monitor_init(void);

/* Run from the highest-priority safety ISR. Slots 0..3 belong to PendSV.
 * A repaired mismatch returns SAFETY_ERR_INTEGRITY. A fatal mismatch
 * requests reset and returns SAFETY_ERR_STATE if reset returns. */
safety_status_t mps2_mpu_monitor_check(safety_ss_t *state, uint32_t now_ms);
uint32_t mps2_mpu_fault_count(uint32_t region);
#endif
