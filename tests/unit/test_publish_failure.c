/* SPDX-License-Identifier: Apache-2.0 */
#include "unit_test.h"
#include "safety/channel_monitor.h"

safety_status_t test_publish(volatile safety_mailbox_t *slot, const safety_mailbox_t *frame);
static safety_channel_storage_t storage;
static unsigned calls;

static uint32_t sample_time(void) { return 2U; }

safety_status_t test_publish(volatile safety_mailbox_t *slot, const safety_mailbox_t *frame)
{
    ++calls;
    UT_CHECK(slot == &storage.slot);
    UT_CHECK(frame->sequence == UINT32_MAX && frame->schema_id == 3U);
    UT_CHECK(frame->timestamp_ms == 2U && frame->data_len == 1U && frame->data[0] == 42U);
    return calls == 1U ? SAFETY_ERR_STATE : SAFETY_OK;
}

int main(void)
{
    const safety_channel_config_t config = {
        .storage = &storage, .sender_ms = sample_time, .schema_id = 3U, .failure_limit = 3U
    };
    const uint8_t value = 42U;
    storage.next_sequence = UINT32_MAX;
    UT_CHECK(safety_channel_send(&config, &value, 1U) == SAFETY_ERR_STATE);
    UT_CHECK(calls == 1U && storage.next_sequence == UINT32_MAX && storage.slot.committed == 0U);
    UT_CHECK(safety_channel_send(&config, &value, 1U) == SAFETY_OK);
    UT_CHECK(calls == 2U && storage.next_sequence == 0U);
    return ut_summary("publish_failure");
}
