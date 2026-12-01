/* SPDX-License-Identifier: Apache-2.0 */
/* SSR-017-MBX / SSR-019-MBX: recovery, consecutive failures and stop latch. */
#include "unit_test.h"
#include "safety/channel_monitor.h"
#include "safety/crc32.h"

typedef struct
{
    uint32_t stops;
    safety_ss_level_t notified;
    bool notification_preceded_stop;
} fixture_t;

static bool check(void *ctx, const uint8_t *data, uint32_t len, uint32_t schema)
{
    (void)ctx;
    return schema == 1U && len == 1U && data[0] <= 100U;
}

static void notify(void *ctx, safety_ss_level_t level)
{
    ((fixture_t *)ctx)->notified = level;
}

static void suspend_qm(void *ctx)
{
    fixture_t *test = ctx;
    test->notification_preceded_stop = test->notified == SAFETY_SS_LEVEL2_CONTROLLED_STOP;
    test->stops++;
}

static void reset(void *ctx)
{
    (void)ctx;
    UT_CHECK(false);
}

static uint32_t sender_ms(void)
{
    return 100U;
}

static void test_configured_channel(void)
{
    fixture_t test = { 0 };
    const safety_ss_ops_t ops = { .suspend_qm = suspend_qm, .app_notify = notify,
                                  .system_reset = reset, .ctx = &test };
    safety_channel_storage_t storage = { .slot = { .committed = 1U }, .next_sequence = 77U };
    safety_channel_config_t config = { .storage = &storage, .schema_id = 1U,
        .max_age_ms = 2U, .failure_limit = 2U, .sender_ms = sender_ms };
    safety_channel_monitor_t monitor = { 0 };
    const uint8_t value = 42U;
    uint8_t out = 0U;
    UT_CHECK(safety_channel_receive(NULL, 100U, &out, 1U, NULL) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_channel_receive(&monitor, 100U, &out, 1U, NULL) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_channel_open(NULL, &config, &ops, check) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_channel_open(&monitor, NULL, &ops, check) == SAFETY_ERR_PARAM);
    safety_channel_config_t invalid = config;
    invalid.storage = NULL;
    UT_CHECK(safety_channel_open(&monitor, &invalid, &ops, check) == SAFETY_ERR_PARAM);
    invalid = config;
    invalid.sender_ms = NULL;
    UT_CHECK(safety_channel_open(&monitor, &invalid, &ops, check) == SAFETY_ERR_PARAM);
    invalid = config;
    invalid.failure_limit = 0U;
    UT_CHECK(safety_channel_open(&monitor, &invalid, &ops, check) == SAFETY_ERR_PARAM);
    UT_CHECK(storage.slot.committed == 1U && storage.next_sequence == 77U);

    UT_CHECK(safety_channel_open(&monitor, &config, &ops, check) == SAFETY_OK);
    UT_CHECK(storage.slot.committed == 0U && storage.next_sequence == 0U);
    UT_CHECK(safety_channel_send(NULL, &value, 1U) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_channel_send(&config, NULL, 1U) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_channel_send(&config, &value, SAFETY_MAILBOX_DATA_MAX + 1U) == SAFETY_ERR_PARAM);
    UT_CHECK(storage.slot.committed == 0U && storage.next_sequence == 0U);
    UT_CHECK(safety_channel_send(&config, &value, 1U) == SAFETY_OK);
    UT_CHECK(safety_channel_receive(&monitor, 102U, &out, 1U, NULL) == SAFETY_OK);
    UT_CHECK(out == value && storage.next_sequence == 1U);
    UT_CHECK(safety_channel_send(&config, &value, 1U) == SAFETY_OK);
    UT_CHECK(safety_channel_receive(&monitor, 103U, &out, 1U, NULL) == SAFETY_ERR_STALE);
    /* A CRC-valid frame for another schema must also count toward the limit. */
    safety_mailbox_t other = { .sequence = 1U, .timestamp_ms = 100U, .schema_id = 2U,
                               .data_len = 1U, .data = { 10U } };
    UT_CHECK(safety_mailbox_publish(&storage.slot, &other) == SAFETY_OK);
    UT_CHECK(safety_channel_receive(&monitor, 102U, &out, 1U, NULL) == SAFETY_ERR_RANGE);
    UT_CHECK(test.stops == 1U && out == value);

    UT_CHECK(safety_channel_open(&monitor, &config, &ops, check) == SAFETY_OK);
    UT_CHECK(storage.slot.committed == 0U && storage.next_sequence == 0U);
    monitor.rx.expected_sequence = UINT32_MAX;
    storage.next_sequence = UINT32_MAX;
    UT_CHECK(safety_channel_send(&config, &value, 1U) == SAFETY_OK);
    UT_CHECK(safety_channel_receive(&monitor, 100U, &out, 1U, NULL) == SAFETY_OK);
    UT_CHECK(safety_channel_send(&config, &value, 1U) == SAFETY_OK);
    UT_CHECK(safety_channel_receive(&monitor, 100U, &out, 1U, NULL) == SAFETY_OK);
    UT_CHECK(storage.next_sequence == 1U);
}

int main(void)
{
    fixture_t test = { 0 };
    const safety_ss_ops_t ops = { .suspend_qm = suspend_qm, .app_notify = notify,
                                  .system_reset = reset, .ctx = &test };
    safety_channel_monitor_t monitor = { 0 };
    safety_mailbox_t message = { 0 };
    safety_mailbox_t frame = { .data_len = 1U, .schema_id = 1U, .data = { 42U } };
    uint8_t out = 0U;
    uint32_t i;
    safety_ss_ops_t incomplete = ops;
    UT_CHECK(safety_channel_cycle(NULL, 0U, &message, &out, 1U, NULL) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_channel_cycle(&monitor, 0U, &message, &out, 1U, NULL) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_channel_init(NULL, &ops, check) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_channel_init(&monitor, NULL, check) == SAFETY_ERR_PARAM);
    incomplete.app_notify = NULL;
    UT_CHECK(safety_channel_init(&monitor, &incomplete, check) == SAFETY_ERR_PARAM);
    incomplete = ops;
    incomplete.suspend_qm = NULL;
    UT_CHECK(safety_channel_init(&monitor, &incomplete, check) == SAFETY_ERR_PARAM);
    incomplete = ops;
    incomplete.system_reset = NULL;
    UT_CHECK(safety_channel_init(&monitor, &incomplete, check) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_mailbox_publish(&message, &frame) == SAFETY_OK);
    UT_CHECK(safety_channel_init(&monitor, &ops, NULL) == SAFETY_ERR_PARAM);
    UT_CHECK(safety_channel_init(&monitor, &ops, check) == SAFETY_OK);
    UT_CHECK(safety_channel_cycle(&monitor, 0U, &message, &out, 0U, NULL) == SAFETY_ERR_PARAM);
    UT_CHECK(monitor.state.level == SAFETY_SS_LEVEL0_NORMAL && out == 0U);
    UT_CHECK(safety_channel_cycle(&monitor, SAFETY_MAILBOX_MAX_AGE_MS + 1U,
                                  &message, &out, 1U, NULL) == SAFETY_ERR_STALE);
    UT_CHECK(monitor.state.level == SAFETY_SS_LEVEL1_DEGRADED && out == 0U);
    frame.timestamp_ms = SAFETY_MAILBOX_MAX_AGE_MS + 1U;
    UT_CHECK(safety_mailbox_publish(&message, &frame) == SAFETY_OK);
    UT_CHECK(safety_channel_cycle(&monitor, message.timestamp_ms, &message, &out, 1U, NULL)
             == SAFETY_OK);
    UT_CHECK(monitor.state.level == SAFETY_SS_LEVEL0_NORMAL && out == 42U);
    UT_CHECK(safety_channel_cycle(&monitor, frame.timestamp_ms, &message, &out, 1U, NULL)
             == SAFETY_ERR_SEQUENCE);
    UT_CHECK(monitor.state.level == SAFETY_SS_LEVEL1_DEGRADED);
    frame.sequence++;
    UT_CHECK(safety_mailbox_publish(&message, &frame) == SAFETY_OK);
    UT_CHECK(safety_channel_cycle(&monitor, frame.timestamp_ms, &message, &out, 1U, NULL)
             == SAFETY_OK);
    frame.sequence++;
    frame.schema_id = 2U;
    UT_CHECK(safety_mailbox_publish(&message, &frame) == SAFETY_OK);
    UT_CHECK(safety_channel_cycle(&monitor, message.timestamp_ms, &message, &out, 1U, NULL) == SAFETY_ERR_RANGE);
    UT_CHECK(test.notified == SAFETY_SS_LEVEL1_DEGRADED);
    frame.schema_id = 1U;
    UT_CHECK(safety_mailbox_publish(&message, &frame) == SAFETY_OK);
    UT_CHECK(safety_channel_cycle(&monitor, message.timestamp_ms, &message, &out, 1U, NULL) == SAFETY_OK);
    UT_CHECK(out == 42U && monitor.state.level == SAFETY_SS_LEVEL0_NORMAL);
    message.crc ^= 1U;
    for (i = 0U; i < SAFETY_MAILBOX_FAILURE_LIMIT; i++)
    {
        UT_CHECK(test.stops == 0U);
        UT_CHECK(safety_channel_cycle(&monitor, message.timestamp_ms, &message, &out, 1U, NULL)
                 == SAFETY_ERR_CRC_FAIL);
    }
    UT_CHECK(test.stops == 1U && test.notification_preceded_stop);
    message.crc ^= 1U;
    UT_CHECK(safety_channel_cycle(&monitor, message.timestamp_ms, &message, &out, 1U, NULL) == SAFETY_ERR_STATE);
    UT_CHECK(test.stops == 1U && monitor.state.level == SAFETY_SS_LEVEL2_CONTROLLED_STOP);
    test_configured_channel();
    return ut_summary("channel_monitor");
}
