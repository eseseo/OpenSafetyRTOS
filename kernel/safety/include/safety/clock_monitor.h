/* SPDX-License-Identifier: Apache-2.0 */
#ifndef SAFETY_CLOCK_MONITOR_H
#define SAFETY_CLOCK_MONITOR_H

#include "safety/safe_state.h"

#ifndef SAFETY_CLOCK_DEVIATION_PCT
#define SAFETY_CLOCK_DEVIATION_PCT 5U
#endif
#ifndef SAFETY_CLOCK_FAULT_LIMIT
#define SAFETY_CLOCK_FAULT_LIMIT 3U
#endif
SAFETY_STATIC_ASSERT(SAFETY_CLOCK_DEVIATION_PCT < 100U, clock_tolerance_below_100);
SAFETY_STATIC_ASSERT(SAFETY_CLOCK_FAULT_LIMIT >= 1U, positive_clock_fault_limit);

typedef struct
{
    uint32_t monitored_hz;
    uint32_t reference_hz;
    uint32_t previous_monitored;
    uint32_t previous_reference;
    uint32_t consecutive_faults;
} safety_clock_monitor_t;

/** SSR-024/025. Supply paired readings of free-running unsigned 32-bit up
 * counters. Sample before either counter completes a full revolution. Size
 * the observation interval for reference quantization and acquisition skew.
 * Initialize the state manager and baseline both counters before supervision.
 */
safety_status_t safety_clock_monitor_init(safety_clock_monitor_t *clock,
    uint32_t monitored_hz, uint32_t reference_hz, uint32_t monitored, uint32_t reference);
safety_status_t safety_clock_monitor_check(safety_clock_monitor_t *clock,
    safety_ss_t *state, uint32_t monitored, uint32_t reference);

#endif
