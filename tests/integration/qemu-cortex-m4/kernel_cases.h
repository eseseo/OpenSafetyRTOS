/* SPDX-License-Identifier: Apache-2.0 */
#ifndef OSR_KERNEL_CASES_H
#define OSR_KERNEL_CASES_H
void *osr_kernel_create(void);
void osr_kernel_create_witness(void);
void osr_kernel_probe(void *object, volatile uint32_t *progress, TaskHandle_t verifier);
void osr_kernel_verify(TaskHandle_t probe, volatile const uint32_t *progress, void *object);
#endif
