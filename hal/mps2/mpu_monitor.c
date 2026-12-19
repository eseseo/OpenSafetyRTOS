/* SPDX-License-Identifier: Apache-2.0 */
#include "mpu_monitor.h"
#include "safety/crc32.h"

#define MPU_REG(address) (*(volatile uint32_t *)(address))
#define TYPE_REG MPU_REG(0xE000ED90UL)
#define CTRL_REG MPU_REG(0xE000ED94UL)
#define SELECT_REG MPU_REG(0xE000ED98UL)
#define BASE_REG MPU_REG(0xE000ED9CUL)
#define ATTR_REG MPU_REG(0xE000EDA0UL)
#define BASE_MASK 0xFFFFFFE0UL
#define FIRST_STATIC 4U
#define STATIC_COUNT 4U
#define STOP_LIMIT 3U

typedef struct
{
    uint32_t base;
    uint32_t attr;
} region_t;

typedef struct
{
    uint32_t ctrl;
    region_t regions[STATIC_COUNT];
} static_map_t;

static static_map_t expected;
static uint32_t expected_crc;
static bool initialized;
static volatile struct
{
    uint32_t count;
    uint32_t timestamp_ms;
    region_t observed;
} faults[STATIC_COUNT];

static uint32_t map_crc(void)
{
    return safety_crc32((const uint8_t *)&expected, sizeof(expected));
}

static region_t read_selected(void)
{
    region_t region;
    region.base = BASE_REG & BASE_MASK;
    region.attr = ATTR_REG;
    return region;
}

bool mps2_mpu_monitor_init(void)
{
    if (initialized || ((TYPE_REG >> 8U) & 0xffU) != 8U || (CTRL_REG & 1U) == 0U)
    {
        return false;
    }
    const uint32_t saved = SELECT_REG;
    expected.ctrl = CTRL_REG;
    for (uint32_t i = 0U; i < STATIC_COUNT; i++)
    {
        SELECT_REG = FIRST_STATIC + i;
        expected.regions[i] = read_selected();
    }
    SELECT_REG = saved;
    expected_crc = map_crc();
    initialized = true;
    return true;
}

uint32_t mps2_mpu_fault_count(uint32_t region)
{
    return region >= FIRST_STATIC && region < FIRST_STATIC + STATIC_COUNT ?
        faults[region - FIRST_STATIC].count : 0U;
}

safety_status_t mps2_mpu_monitor_check(safety_ss_t *state, uint32_t now_ms)
{
    if (!initialized || expected_crc != map_crc() || CTRL_REG != expected.ctrl)
    {
        (void)safety_ss_enter(state, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
        return SAFETY_ERR_STATE;
    }
    const uint32_t saved = SELECT_REG;
    safety_ss_level_t requested = SAFETY_SS_LEVEL0_NORMAL;
    for (uint32_t i = 0U; i < STATIC_COUNT; i++)
    {
        SELECT_REG = FIRST_STATIC + i;
        const region_t actual = read_selected();
        const region_t target = expected.regions[i];
        if (actual.base == target.base && actual.attr == target.attr)
        {
            continue;
        }
        faults[i].timestamp_ms = now_ms;
        faults[i].observed = actual;
        if (faults[i].count < STOP_LIMIT)
        {
            faults[i].count++;
        }
        /* Repair only this slot, preserving the current task map. */
        BASE_REG = target.base;
        ATTR_REG = target.attr;
        __asm__ volatile("dsb\n\tisb" ::: "memory");
        const region_t restored = read_selected();
        if (restored.base != target.base || restored.attr != target.attr)
        {
            requested = SAFETY_SS_LEVEL3_EMERGENCY_RESET;
            break;
        }
        if (faults[i].count >= STOP_LIMIT)
        {
            requested = SAFETY_SS_LEVEL2_CONTROLLED_STOP;
        }
        else if (requested == SAFETY_SS_LEVEL0_NORMAL)
        {
            requested = SAFETY_SS_LEVEL1_DEGRADED;
        }
    }
    SELECT_REG = saved;
    if (requested == SAFETY_SS_LEVEL0_NORMAL)
    {
        return SAFETY_OK;
    }
    if (requested > safety_ss_get_level(state))
    {
        (void)safety_ss_enter(state, requested);
    }
    return requested == SAFETY_SS_LEVEL3_EMERGENCY_RESET ? SAFETY_ERR_STATE : SAFETY_ERR_INTEGRITY;
}
