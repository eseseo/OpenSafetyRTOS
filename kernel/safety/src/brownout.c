/* SPDX-License-Identifier: Apache-2.0 */
#include "safety/brownout.h"
#include "reset_history_internal.h"
#include "safety/crc32.h"

#define BOD_WRITING 0x424F4401U
#define BOD_READY   0x424F4402U
#define BOD_COMMIT  0x424F4403U

static uint32_t event_crc(uint32_t slot, uint32_t timestamp, uint32_t cause, uint32_t consecutive)
{
    const uint32_t words[] = { BOD_READY, slot, timestamp, cause, consecutive };
    return safety_crc32((const uint8_t *)words, sizeof(words));
}

void safety_bod_irq_handler(volatile safety_bod_pending_t *pending, uint32_t slot,
                            uint32_t timestamp, const volatile safety_reset_history_t *history,
                            safety_ss_t *state)
{
    if ((pending != NULL) && (history != NULL) && (pending->marker == 0U))
    {
        pending->marker = BOD_WRITING;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        safety_reset_history_t next = *history;
        (void)safety_boot_check_reset_cause(&next, SAFETY_RESET_BROWNOUT);
        pending->slot = slot;
        pending->timestamp = timestamp;
        pending->cause = SAFETY_RESET_BROWNOUT;
        pending->consecutive = next.consecutive;
        pending->crc = event_crc(slot, timestamp, SAFETY_RESET_BROWNOUT, next.consecutive);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        pending->marker = BOD_READY;
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    (void)safety_ss_enter(state, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
}

safety_status_t safety_bod_recover(volatile safety_bod_pending_t *pending,
                                   volatile safety_reset_history_t *history,
                                   const safety_bod_store_t *store)
{
    if ((pending == NULL) || (history == NULL) || (store == NULL) ||
        (store->read == NULL) || (store->write == NULL))
    {
        return SAFETY_ERR_PARAM;
    }
    const safety_bod_pending_t event = *pending;
    if ((event.marker != BOD_READY) || (event.slot >= store->slots) ||
        (event.cause != SAFETY_RESET_BROWNOUT) ||
        (event.crc != event_crc(event.slot, event.timestamp, event.cause, event.consecutive)))
    {
        return SAFETY_ERR_INTEGRITY;
    }
    const uint32_t expected[] = { event.timestamp, event.cause, event.consecutive,
                                  event.crc, BOD_COMMIT };
    uint32_t commit;
    if (!store->read(store->ctx, event.slot, SAFETY_BOD_SLOT_WORDS - 1U, &commit))
    {
        return SAFETY_ERR_STATE;
    }
    for (uint32_t word = 0U; word < SAFETY_BOD_SLOT_WORDS; word++)
    {
        uint32_t value;
        if (!store->read(store->ctx, event.slot, word, &value))
        {
            return SAFETY_ERR_STATE;
        }
        if (value != expected[word])
        {
            if (commit == BOD_COMMIT)
            {
                return SAFETY_ERR_INTEGRITY;
            }
            if (!store->write(store->ctx, event.slot, word, expected[word]) ||
                !store->read(store->ctx, event.slot, word, &value) || value != expected[word])
            {
                return SAFETY_ERR_STATE;
            }
        }
    }
    /* Idempotent even if reset splits the boot history publication. */
    safety_reset_history_restore_brownout(history, event.consecutive);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    pending->marker = 0U;
    return SAFETY_OK;
}
