/* SPDX-License-Identifier: Apache-2.0 */
#include "FreeRTOS.h"
#include "task.h"
#include "safety_timer.h"
#include "safety/dma_guard.h"

#define RW_XN (portMPU_REGION_READ_WRITE | portMPU_REGION_EXECUTE_NEVER)
#define RNR  (*(volatile uint32_t *)0xE000ED98UL)
#define RBAR (*(volatile const uint32_t *)0xE000ED9CUL)
#define RASR (*(volatile const uint32_t *)0xE000EDA0UL)
#define ICSR (*(volatile const uint32_t *)0xE000ED04UL)

/* Each row is a naturally aligned region. A and B share only the mailbox. */
static volatile uint32_t private_data[2][8] __attribute__((aligned(32)));
static volatile uint32_t mailbox[8] __attribute__((aligned(32)));
static StackType_t stacks[2][128] __attribute__((aligned(512)));
static StaticTask_t tcbs[2];
static uint32_t phase;
static uint32_t static_base[4], static_attr[4];

void osr_switch_pass(void) __attribute__((noreturn));
void osr_switch_create(void);
void osr_switch_run(void);

static void writer(void *arg)
{
    const uintptr_t id = (uintptr_t)arg;
    for (;;)
    {
        uint32_t control;
        __asm__ volatile("mrs %0, control" : "=r"(control));
        if ((control & 1U) == 0U)
        {
            osr_boot_test_fail();
        }
        private_data[id][0] = 0xAC00U + id;
        /* B requests one byte beyond the four-byte destination window. */
        private_data[id][1] = sizeof(uint32_t) + id;
        mailbox[id] = private_data[id][0];
        /* Keep sampling possible in thread mode, outside a system call. */
        __asm__ volatile("wfi");
    }
}

/* AN386 fixture backend: synchronous byte copy, with no DMA MMIO. */
static safety_status_t copy_bytes(void *ctx, uint32_t src, uint32_t dst, uint32_t bytes)
{
    (*(uint32_t *)ctx)++;
    for (uint32_t i = 0U; i < bytes; i++)
    {
        ((volatile uint8_t *)dst)[i] = ((volatile const uint8_t *)src)[i];
    }
    return SAFETY_OK;
}

static void check_dma_request(uint32_t id)
{
    const uint32_t src = (uintptr_t)&private_data[id][0];
    const uint32_t dst = (uintptr_t)&mailbox[4];
    const safety_dma_window_t readable = { src, src + sizeof(private_data[id]) - 1U };
    const safety_dma_window_t writable = { dst, dst + sizeof(mailbox[4]) - 1U };
    uint32_t calls = 0U;
    mailbox[4] = 0U;
    const safety_status_t status = safety_dma_request(readable, writable, src, dst,
        private_data[id][1], copy_bytes, &calls);
    if (id == 0U)
    {
        if (status != SAFETY_OK || calls != 1U || mailbox[4] != 0xAC00U)
        {
            osr_boot_test_fail();
        }
    }
    else if (status != SAFETY_ERR_DMA_VIOLATION || calls != 0U || mailbox[4] != 0U)
    {
        osr_boot_test_fail();
    }
}

static void inspect_switch(uint32_t now_ms)
{
    const uint32_t id = phase % 2U;
    uint32_t psp;
    (void)now_ms;
    __asm__ volatile("mrs %0, psp" : "=r"(psp));
    /* Ignore nested exceptions and samples from other task stacks. */
    if ((ICSR & (1U << 11)) == 0U || psp < (uintptr_t)stacks[id] ||
        psp >= (uintptr_t)(stacks[id] + 128) || mailbox[id] != 0xAC00U + id)
    {
        return;
    }
    if ((*(volatile const uint32_t *)0xE000ED94UL & 1U) == 0U)
    {
        osr_boot_test_fail();
    }
    const uint32_t selected = RNR;
    const uintptr_t bases[] = { (uintptr_t)private_data[id], (uintptr_t)mailbox,
                                0U, (uintptr_t)stacks[id] };
    const uint32_t attrs[] = { RW_XN | 9U, RW_XN | 9U, 0U,
        RW_XN | 17U | (configTEX_S_C_B_SRAM << portMPU_RASR_TEX_S_C_B_LOCATION) };
    for (uint32_t region = 0U; region < 8U; region++)
    {
        RNR = region;
        const uintptr_t base = region < 4U ? bases[region] : static_base[region - 4U];
        const uint32_t attr = region < 4U ? attrs[region] : static_attr[region - 4U];
        if ((RBAR & 0xFFFFFFE0U) != base || RASR != attr)
        {
            osr_boot_test_fail();
        }
    }
    RNR = selected;
    check_dma_request(id);
    phase++;
    if (phase == 3U)
    {
        osr_switch_pass();
    }
}

void osr_switch_create(void)
{
    for (uintptr_t id = 0U; id < 2U; id++)
    {
        const TaskParameters_t params = {
            .pvTaskCode = writer, .pcName = "writer", .usStackDepth = 128U,
            .pvParameters = (void *)id, .uxPriority = 1U, .puxStackBuffer = stacks[id],
            .xRegions = { { (void *)private_data[id], sizeof(private_data[id]), RW_XN },
                          { (void *)mailbox, sizeof(mailbox), RW_XN } },
            .pxTaskBuffer = &tcbs[id]
        };
        TaskHandle_t task;
        if (xTaskCreateRestrictedStatic(&params, &task) != pdPASS)
        {
            osr_boot_test_fail();
        }
    }
}

void osr_switch_run(void)
{
    const uint32_t selected = RNR;
    for (uint32_t i = 0U; i < 4U; i++)
    {
        RNR = i + 4U;
        static_base[i] = RBAR & 0xFFFFFFE0U;
        static_attr[i] = RASR;
        /* Higher-numbered fixed regions win. Exclude any overlap with the
         * peer's private words, even when its dynamic slot is disabled. */
        if ((static_attr[i] & 1U) != 0U)
        {
            uint64_t size = UINT64_C(1) << (((static_attr[i] >> 1U) & 31U) + 1U);
            uint64_t start = static_base[i] & ~(size - 1U);
            if (start < (uintptr_t)private_data + sizeof(private_data) &&
                start + size > (uintptr_t)private_data)
            {
                osr_boot_test_fail();
            }
        }
    }
    RNR = selected;
    if (!mps2_safety_timer_start(1U, inspect_switch, osr_boot_test_fail))
    {
        osr_boot_test_fail();
    }
    vTaskSuspend(NULL);
    osr_boot_test_fail();
}
