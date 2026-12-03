/* SPDX-License-Identifier: Apache-2.0 */
#ifndef SAFETY_BROWNOUT_H
#define SAFETY_BROWNOUT_H

#include "safety/reset_history.h"

/* Persistent slot word order: timestamp, cause, abnormal-reset streak, CRC,
 * commit. The CRC also binds the slot index. Slots are provisioned erased. */
#define SAFETY_BOD_SLOT_WORDS 5U
#define SAFETY_BOD_EMPTY UINT32_MAX

typedef struct
{
    uint32_t marker;
    uint32_t slot;
    uint32_t timestamp;
    uint32_t cause;
    uint32_t consecutive;
    uint32_t crc;
} safety_bod_pending_t;

typedef struct
{
    uint32_t slots;
    void *ctx;
    bool (*read)(void *ctx, uint32_t slot, uint32_t word, uint32_t *value);
    /* Return only after durable completion. Replaying an interrupted word
     * with the same value must be supported by the storage adapter. */
    bool (*write)(void *ctx, uint32_t slot, uint32_t word, uint32_t value);
} safety_bod_store_t;

/* Call with a preallocated fresh slot and a snapshot of the prior boot's
 * reset history. Reserve a single writer and retain pending across resets.
 * Boot must recover before rearming this IRQ or releasing QM tasks. */
void safety_bod_irq_handler(volatile safety_bod_pending_t *pending, uint32_t slot,
                            uint32_t timestamp, const volatile safety_reset_history_t *history,
                            safety_ss_t *state);

/* Return OK only after verifying the committed slot and publishing the
 * retained boot history. Missing/incomplete intent or storage errors require
 * fail-closed startup. Call only when a BOD intent or hardware BOR is present. */
safety_status_t safety_bod_recover(volatile safety_bod_pending_t *pending,
                                   volatile safety_reset_history_t *history,
                                   const safety_bod_store_t *store);
#endif
