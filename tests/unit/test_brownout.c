/* SPDX-License-Identifier: Apache-2.0 */
#include "unit_test.h"
#include "safety/brownout.h"
#include <string.h>

typedef struct
{
    uint32_t words[2][SAFETY_BOD_SLOT_WORDS];
    unsigned reads, writes, fail_read, fail_write;
    bool ignore_write;
} storage_t;

static bool read_word(void *ctx, uint32_t slot, uint32_t word, uint32_t *out)
{
    storage_t *s = ctx;
    if (++s->reads == s->fail_read) { return false; }
    *out = s->words[slot][word];
    return true;
}

static bool write_word(void *ctx, uint32_t slot, uint32_t word, uint32_t value)
{
    storage_t *s = ctx;
    if (++s->writes == s->fail_write) { return false; }
    if (!s->ignore_write) { s->words[slot][word] = value; }
    return true;
}

static void reset(void *ctx)
{
    (*(unsigned *)ctx)++;
}

int main(void)
{
    storage_t memory = { 0 };
    memset(memory.words, 0xff, sizeof(memory.words));
    const safety_bod_store_t store = { 2U, &memory, read_word, write_word };
    safety_reset_history_t history;
    (void)safety_boot_check_reset_cause(&history, SAFETY_RESET_POWER_ON);
    safety_bod_pending_t pending = { 0 };
    unsigned resets = 0U;
    const safety_ss_ops_t ops = { .system_reset = reset, .ctx = &resets };
    safety_ss_t ss;
    UT_CHECK(safety_ss_init(&ss, &ops) == SAFETY_OK);
    safety_bod_irq_handler(NULL, 0U, 0U, &history, &ss);
    safety_bod_irq_handler(&pending, 0U, 0U, NULL, &ss);
    UT_CHECK(resets == 2U && pending.marker == 0U);
    safety_bod_irq_handler(&pending, 0U, 10U, &history, &ss);
    safety_bod_irq_handler(&pending, 1U, 99U, &history, &ss);
    UT_CHECK(resets == 4U && ss.level == SAFETY_SS_LEVEL3_EMERGENCY_RESET);
    UT_CHECK(safety_bod_recover(NULL, &history, &store) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_bod_recover(&pending, NULL, &store) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_bod_recover(&pending, &history, NULL) == SAFETY_ERR_PARAM);
    safety_bod_store_t invalid = store;
    invalid.read = NULL;
    UT_CHECK(safety_bod_recover(&pending, &history, &invalid) == SAFETY_ERR_PARAM);
    invalid = store;
    invalid.write = NULL;
    UT_CHECK(safety_bod_recover(&pending, &history, &invalid) == SAFETY_ERR_PARAM);
    const safety_bod_pending_t event = pending;
    pending.marker ^= 1U;
    UT_CHECK(safety_bod_recover(&pending, &history, &store) == SAFETY_ERR_INTEGRITY);
    pending = event;
    pending.slot = 2U;
    UT_CHECK(safety_bod_recover(&pending, &history, &store) == SAFETY_ERR_INTEGRITY);
    pending = event;
    pending.cause = SAFETY_RESET_SOFTWARE;
    UT_CHECK(safety_bod_recover(&pending, &history, &store) == SAFETY_ERR_INTEGRITY);
    pending = event;
    pending.timestamp++;
    UT_CHECK(safety_bod_recover(&pending, &history, &store) == SAFETY_ERR_INTEGRITY);
    pending = event;
    /* Initial commit read, data read and post-write verification read. */
    for (unsigned n = 1U; n <= 3U; n++)
    {
        memory.reads = 0U;
        memory.fail_read = n;
        UT_CHECK(safety_bod_recover(&pending, &history, &store) == SAFETY_ERR_STATE);
        UT_CHECK(history.consecutive == 0U && pending.marker == event.marker);
    }
    memory.fail_read = 0U;
    memory.ignore_write = true;
    UT_CHECK(safety_bod_recover(&pending, &history, &store) == SAFETY_ERR_STATE);
    memory.ignore_write = false;
    UT_CHECK(safety_bod_recover(&pending, &history, &store) == SAFETY_OK);
    UT_CHECK(memory.words[0][0] == 10U && memory.words[0][1] == SAFETY_RESET_BROWNOUT &&
             memory.words[0][2] == 1U && history.consecutive == 1U && pending.marker == 0U);
    uint32_t first[SAFETY_BOD_SLOT_WORDS];
    memcpy(first, memory.words[0], sizeof(first));
    safety_bod_irq_handler(&pending, 1U, 11U, &history, &ss);
    const safety_bod_pending_t second = pending;
    /* Retry after losing power at every record word, including commit. */
    for (unsigned n = 0U; n < SAFETY_BOD_SLOT_WORDS; n++)
    {
        memory.fail_write = memory.writes + 1U;
        UT_CHECK(safety_bod_recover(&pending, &history, &store) == SAFETY_ERR_STATE);
        memory.fail_write = memory.writes + 2U;
        UT_CHECK(safety_bod_recover(&pending, &history, &store) ==
                 (n + 1U == SAFETY_BOD_SLOT_WORDS ? SAFETY_OK : SAFETY_ERR_STATE));
    }
    UT_CHECK(memory.words[1][0] == 11U && memory.words[1][2] == 2U && history.consecutive == 2U);
    UT_CHECK(memcmp(first, memory.words[0], sizeof(first)) == 0);
    /* Reset after durable commit but before clearing intent: no new writes. */
    pending = second;
    unsigned writes = memory.writes;
    history.crc ^= 1U;
    UT_CHECK(safety_bod_recover(&pending, &history, &store) == SAFETY_OK);
    UT_CHECK(history.consecutive == 2U && memory.writes == writes && pending.marker == 0U);
    pending = second;
    memory.words[1][0]++;
    UT_CHECK(safety_bod_recover(&pending, &history, &store) == SAFETY_ERR_INTEGRITY);
    UT_CHECK(memory.writes == writes && pending.marker == second.marker);
    return ut_summary("brownout");
}
