/* SPDX-License-Identifier: Apache-2.0 */
#include "safety/clock_monitor.h"

safety_status_t safety_clock_monitor_init(safety_clock_monitor_t *clock,
    uint32_t monitored_hz, uint32_t reference_hz, uint32_t monitored, uint32_t reference)
{
    safety_status_t status = SAFETY_ERR_PARAM;
    if ((clock != NULL) && (monitored_hz != 0U) && (reference_hz != 0U))
    {
        *clock = (safety_clock_monitor_t){ .monitored_hz = monitored_hz,
            .reference_hz = reference_hz, .previous_monitored = monitored,
            .previous_reference = reference };
        status = SAFETY_OK;
    }
    return status;
}

safety_status_t safety_clock_monitor_check(safety_clock_monitor_t *clock,
    safety_ss_t *state, uint32_t monitored, uint32_t reference)
{
    safety_status_t status = SAFETY_ERR_PARAM;
    if ((clock != NULL) && (state != NULL) && (state->ops != NULL) &&
        (clock->monitored_hz != 0U) && (clock->reference_hz != 0U))
    {
        const uint32_t primary_delta = monitored - clock->previous_monitored;
        const uint32_t reference_delta = reference - clock->previous_reference;
        clock->previous_monitored = monitored;
        clock->previous_reference = reference;

        const uint64_t measured = (uint64_t)primary_delta * clock->reference_hz;
        const uint64_t expected = (uint64_t)reference_delta * clock->monitored_hz;
        const uint64_t difference = (measured >= expected) ? (measured - expected) : (expected - measured);
        /* floor(expected * pct / 100), without overflowing a 64-bit product. */
        const uint64_t tolerance = ((expected / 100U) * SAFETY_CLOCK_DEVIATION_PCT) +
                                   (((expected % 100U) * SAFETY_CLOCK_DEVIATION_PCT) / 100U);
        if ((reference_delta != 0U) && (difference <= tolerance))
        {
            clock->consecutive_faults = 0U;
            status = SAFETY_OK;
        }
        else
        {
            if (clock->consecutive_faults < SAFETY_CLOCK_FAULT_LIMIT)
            {
                clock->consecutive_faults++;
            }
            const safety_ss_level_t required = (clock->consecutive_faults == SAFETY_CLOCK_FAULT_LIMIT) ?
                SAFETY_SS_LEVEL3_EMERGENCY_RESET : SAFETY_SS_LEVEL2_CONTROLLED_STOP;
            if (state->level < required)
            {
                (void)safety_ss_enter(state, required);
            }
            status = SAFETY_ERR_CLOCK_DEVIATION;
        }
    }
    return status;
}
