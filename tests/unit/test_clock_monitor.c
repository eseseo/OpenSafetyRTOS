/* SPDX-License-Identifier: Apache-2.0 */
#include "unit_test.h"
#include "safety/clock_monitor.h"

static void record_reset(void *ctx)
{
    (*(uint32_t *)ctx)++;
}

int main(void)
{
    uint32_t resets = 0U;
    const safety_ss_ops_t ops = { .system_reset = record_reset, .ctx = &resets };
    safety_ss_t state = { 0 };
    safety_clock_monitor_t clock = { 0 };
    UT_CHECK(safety_clock_monitor_init(NULL, 1U, 1U, 0U, 0U) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_clock_monitor_init(&clock, 0U, 1U, 0U, 0U) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_clock_monitor_init(&clock, 1U, 0U, 0U, 0U) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_clock_monitor_check(NULL, &state, 1U, 1U) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_clock_monitor_check(&clock, NULL, 1U, 1U) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_clock_monitor_check(&clock, &state, 1U, 1U) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_ss_init(&state, &ops) == SAFETY_OK);
    UT_CHECK(safety_clock_monitor_check(&clock, &state, 1U, 1U) == SAFETY_ERR_PARAM);
    clock.monitored_hz = 1U;
    UT_CHECK(safety_clock_monitor_check(&clock, &state, 1U, 1U) == SAFETY_ERR_PARAM);

    const uint32_t deltas[] = { 949U, 950U, 951U, 1000U, 1049U, 1050U, 1051U };
    for (size_t i = 0U; i < sizeof(deltas) / sizeof(deltas[0]); i++)
    {
        /* Different nominal rates and wrap on both counters. */
        const uint32_t base = UINT32_MAX - 100U;
        UT_CHECK(safety_clock_monitor_init(&clock, 2000U, 1000U, base, base) == SAFETY_OK);
        safety_status_t expected = deltas[i] < 950U || deltas[i] > 1050U ?
            SAFETY_ERR_CLOCK_DEVIATION : SAFETY_OK;
        UT_CHECK(safety_clock_monitor_check(&clock, &state, base + deltas[i], base + 500U) == expected);
    }
    UT_CHECK(safety_clock_monitor_init(&clock, UINT32_MAX, UINT32_MAX, 0U, 0U) == SAFETY_OK);
    UT_CHECK(safety_clock_monitor_check(&clock, &state, UINT32_MAX, UINT32_MAX) == SAFETY_OK);

    UT_CHECK(safety_ss_init(&state, &ops) == SAFETY_OK);
    UT_CHECK(safety_clock_monitor_init(&clock, 1U, 1U, 0U, 0U) == SAFETY_OK);
    UT_CHECK(safety_clock_monitor_check(&clock, &state, 1U, 0U) == SAFETY_ERR_CLOCK_DEVIATION);
    UT_CHECK(state.level == SAFETY_SS_LEVEL2_CONTROLLED_STOP);
    UT_CHECK(safety_clock_monitor_check(&clock, &state, 2U, 1U) == SAFETY_OK);
    UT_CHECK(clock.consecutive_faults == 0U && state.level == SAFETY_SS_LEVEL2_CONTROLLED_STOP);
    UT_CHECK(safety_clock_monitor_check(&clock, &state, 2U, 2U) == SAFETY_ERR_CLOCK_DEVIATION);
    UT_CHECK(safety_clock_monitor_check(&clock, &state, 2U, 2U) == SAFETY_ERR_CLOCK_DEVIATION);
    UT_CHECK(resets == 0U && state.level == SAFETY_SS_LEVEL2_CONTROLLED_STOP);
    UT_CHECK(safety_clock_monitor_check(&clock, &state, 2U, 3U) == SAFETY_ERR_CLOCK_DEVIATION);
    UT_CHECK(safety_clock_monitor_check(&clock, &state, 2U, 4U) == SAFETY_ERR_CLOCK_DEVIATION);
    UT_CHECK(resets == 1U && state.level == SAFETY_SS_LEVEL3_EMERGENCY_RESET);
    return ut_summary("clock_monitor");
}
