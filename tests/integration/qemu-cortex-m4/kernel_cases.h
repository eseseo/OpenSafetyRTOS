/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OSR_KERNEL_CASES_H
#define OSR_KERNEL_CASES_H
#include "safety/safe_state.h"
BaseType_t osr_denied_buffers(void *object);
void *osr_kernel_create(void);
void osr_kernel_create_witness(void);
void osr_kernel_probe(void *object, volatile uint32_t *progress, TaskHandle_t verifier);
void osr_kernel_verify(TaskHandle_t probe, volatile const uint32_t *progress, void *object, safety_ss_t *state);
#endif
