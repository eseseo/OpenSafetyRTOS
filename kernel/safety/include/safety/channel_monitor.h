/* SPDX-License-Identifier: Apache-2.0 */
#ifndef SAFETY_CHANNEL_MONITOR_H
#define SAFETY_CHANNEL_MONITOR_H

#include "safety/mailbox.h"
#include "safety/safe_state.h"

typedef bool (*safety_channel_check_t)(void *, const uint8_t *, uint32_t, uint32_t);

/** One single-core, single-publisher slot in QM-accessible RAM. */
typedef struct
{
    safety_mailbox_t slot;
    uint32_t next_sequence;
} safety_channel_storage_t;

/** Keep this binding in read-only memory. The sender clock must be
 * accessible from QM and use the same millisecond epoch as the safety ISR.
 */
typedef struct
{
    volatile safety_channel_storage_t *storage;
    uint32_t schema_id;
    uint32_t max_age_ms;
    uint32_t failure_limit; /**< Consecutive rejected samples before controlled stop, >= 1. */
    uint32_t (*sender_ms)(void);
} safety_channel_config_t;

/** One monitored QM channel with its own state manager. Initialize before
 * enabling its periodic interrupt. Keep this object at a fixed address.
 * State callbacks execute in ISR context and must be bounded and ISR-safe.
 * @safety_req SSR-010, SSR-017-MBX, SSR-019-MBX
 */
typedef struct
{
    safety_mailbox_rx_t rx;
    safety_ss_t state;
    safety_mailbox_ops_t rx_ops;
    safety_channel_check_t check;
    uint32_t now_ms;
    const safety_channel_config_t *config;
} safety_channel_monitor_t;

/** Context for the schema check is state_ops->ctx. Keep state_ops alive.
 * @safety_req SSR-017-MBX
 */
safety_status_t safety_channel_init(safety_channel_monitor_t *monitor,
                                    const safety_ss_ops_t *state_ops,
                                    safety_channel_check_t check);

/** Call from one periodic ISR. Consume the payload only on SAFETY_OK.
 * @safety_req SSR-018-MBX, SSR-019-MBX
 */
safety_status_t safety_channel_cycle(safety_channel_monitor_t *monitor, uint32_t now_ms,
                                     const volatile safety_mailbox_t *mailbox,
                                     uint8_t *out, uint32_t capacity, uint32_t *len);
/** Boot-time operation with both ends quiescent; starts a new sequence epoch.
 * Keep config at a fixed address for the lifetime of the channel. */
safety_status_t safety_channel_open(safety_channel_monitor_t *monitor,
                                    const safety_channel_config_t *config,
                                    const safety_ss_ops_t *state_ops,
                                    safety_channel_check_t check);

/** Send one value from the configured QM publisher. */
safety_status_t safety_channel_send(const safety_channel_config_t *config,
                                    const uint8_t *value, uint32_t size);

/** Receive from the bound slot in the periodic safety ISR. */
safety_status_t safety_channel_receive(safety_channel_monitor_t *monitor, uint32_t now_ms,
                                       uint8_t *out, uint32_t capacity, uint32_t *len);
#endif
