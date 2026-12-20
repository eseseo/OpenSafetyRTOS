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
#define PENDSV_ACTIVE (MPU_REG(0xE000ED24UL) & (1UL << 10U))
#define TASK_LIMIT configPROTECTED_KERNEL_OBJECT_POOL_SIZE
#define STOP_LIMIT 3U

typedef struct
{
    uint32_t base;
    uint32_t attr;
} region_t;

SAFETY_STATIC_ASSERT(portSTACK_REGION == 3U, an386_stack_slot);
SAFETY_STATIC_ASSERT(portTOTAL_NUM_REGIONS_IN_TCB == 4U, an386_task_slots);

/* Pinned single-core ARM_CM4_MPU port. Read the scheduler identity only.
 * All map pointers used by IRQ8 come from the sealed registration table. */
extern TaskHandle_t volatile pxCurrentTCB;

typedef struct
{
    TaskHandle_t handle;
    uintptr_t stack;
    uintptr_t end;
    const volatile xMPU_SETTINGS *settings;
    xMPU_REGION_REGISTERS saved[FIRST_STATIC];
} task_map_t;

static struct
{
    uint32_t ctrl;
    region_t regions[STATIC_COUNT];
    task_map_t tasks[TASK_LIMIT];
    uint32_t count;
} expected;
static bool deferred;
static uint32_t expected_crc;
static bool initialized;
static volatile struct
{
    uint32_t count;
    uint32_t timestamp_ms;
    region_t observed;
    TaskHandle_t task;
} faults[FIRST_STATIC + STATIC_COUNT];

bool mps2_mpu_register_task(StaticTask_t *tcb, StackType_t *stack,
                            configSTACK_DEPTH_TYPE depth, const MemoryRegion_t *regions)
{
    if (initialized || tcb == NULL || stack == NULL || depth == 0U ||
        expected.count >= TASK_LIMIT || depth > (UINTPTR_MAX - (uintptr_t)stack) / sizeof(*stack))
    {
        return false;
    }
    const uintptr_t start = (uintptr_t)stack;
    const uintptr_t end = start + depth * sizeof(*stack);
    for (uint32_t i = 0U; i < expected.count; i++)
    {
        const task_map_t *other = &expected.tasks[i];
        if (other->handle == (TaskHandle_t)tcb || (start < other->end && end > other->stack))
        {
            return false;
        }
    }
    /* Derive the policy from the creation descriptor, never from live RBAR. */
    static xMPU_SETTINGS scratch;
    vPortStoreTaskMPUSettings(&scratch, regions, stack, depth);
    task_map_t *map = &expected.tasks[expected.count++];
    map->handle = (TaskHandle_t)tcb;
    map->stack = start;
    map->end = end;
    for (uint32_t i = 0U; i < FIRST_STATIC; i++)
    {
        map->saved[i] = scratch.xRegion[i];
    }
    return true;
}

static bool saved_map_valid(const task_map_t *map)
{
    for (uint32_t i = 0U; i < FIRST_STATIC; i++)
    {
        const volatile xMPU_REGION_REGISTERS *slot = &map->settings->xRegion[i];
        if (slot->ulRegionBaseAddress != map->saved[i].ulRegionBaseAddress ||
            slot->ulRegionAttribute != map->saved[i].ulRegionAttribute)
        {
            return false;
        }
    }
    return true;
}

static const task_map_t *active_map(void)
{
    uintptr_t psp;
    __asm__ volatile("mrs %0, psp" : "=r"(psp));
    const TaskHandle_t active = pxCurrentTCB;
    const task_map_t *match = NULL;
    for (uint32_t i = 0U; i < expected.count; i++)
    {
        const task_map_t *map = &expected.tasks[i];
        /* Check dormant tasks too, before their saved permissions are reused. */
        if (!saved_map_valid(map))
        {
            return NULL;
        }
        if (map->handle == active)
        {
            const uintptr_t syscall = (uintptr_t)map->settings->xSystemCallStackInfo.ulSystemCallStackBuffer;
            const uintptr_t limit = syscall + configSYSTEM_CALL_STACK_SIZE * sizeof(uint32_t);
            if ((psp >= map->stack && psp < map->end) || (psp >= syscall && psp < limit))
            {
                match = map;
            }
        }
    }
    return match;
}

static uint32_t map_crc(void)
{
    return safety_crc32((const uint8_t *)&expected, sizeof(expected));
}

#ifdef OSR_TEST_MPU_SHADOW
/* Test image only. Leave the seal and live hardware intact. */
void osr_corrupt_mpu_shadow(void);
void osr_corrupt_mpu_shadow(void)
{
    expected.regions[0].attr ^= portMPU_REGION_EXECUTE_NEVER;
}
#endif

#ifdef OSR_TEST_MPU_STUCK
void osr_mpu_after_write(uint32_t slot);
#endif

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
    if (expected.count == 0U)
    {
        return false;
    }
    for (uint32_t i = 0U; i < expected.count; i++)
    {
        task_map_t *map = &expected.tasks[i];
        map->settings = xTaskGetMPUSettings(map->handle);
        if (!saved_map_valid(map))
        {
            return false;
        }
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
    return region < FIRST_STATIC + STATIC_COUNT ? faults[region].count : 0U;
}

safety_status_t mps2_mpu_monitor_check(safety_ss_t *state, uint32_t now_ms)
{
    if (!initialized || expected_crc != map_crc())
    {
        (void)safety_ss_enter(state, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
        return SAFETY_ERR_STATE;
    }
    /* PendSV updates pxCurrentTCB, MPU_CTRL and PSP in distinct instructions.
     * Never repair a transient map with the previous task's permissions. */
    if (PENDSV_ACTIVE != 0U)
    {
        if (deferred)
        {
            (void)safety_ss_enter(state, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
            return SAFETY_ERR_STATE;
        }
        deferred = true;
        return SAFETY_ERR_MPU_TRANSITION;
    }
    deferred = false;
    const task_map_t *task = active_map();
    if (CTRL_REG != expected.ctrl || task == NULL)
    {
        (void)safety_ss_enter(state, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
        return SAFETY_ERR_STATE;
    }
    const uint32_t saved = SELECT_REG;
    safety_ss_level_t requested = SAFETY_SS_LEVEL0_NORMAL;
    for (uint32_t i = 0U; i < FIRST_STATIC + STATIC_COUNT; i++)
    {
        SELECT_REG = i;
        const region_t actual = read_selected();
        region_t target;
        if (i < FIRST_STATIC)
        {
            /* FreeRTOS stores stack first, then configurable slots 0..2. */
            const xMPU_REGION_REGISTERS *slot = &task->saved[i == portSTACK_REGION ? 0U : i + 1U];
            target.base = slot->ulRegionBaseAddress & BASE_MASK;
            target.attr = slot->ulRegionAttribute;
        }
        else
        {
            target = expected.regions[i - FIRST_STATIC];
        }
        if (actual.base == target.base && actual.attr == target.attr)
        {
            continue;
        }
        faults[i].task = task->handle;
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
#ifdef OSR_TEST_MPU_STUCK
        osr_mpu_after_write(i);
#endif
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
