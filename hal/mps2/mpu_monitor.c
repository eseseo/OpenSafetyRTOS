/* SPDX-License-Identifier: Apache-2.0 */
#include "mpu_monitor.h"
#include "safety/crc32.h"

#define MPU_REG(address) (*(volatile uint32_t *)(address))
#ifdef OSR_TEST_MPU_MATRIX
/* Writable stand-in for the read-only DREGION register in isolated tests. */
static volatile uint32_t TYPE_REG;
#else
#define TYPE_REG MPU_REG(0xE000ED90UL)
#endif
#define CTRL_REG MPU_REG(0xE000ED94UL)
#define SELECT_REG MPU_REG(0xE000ED98UL)
#define BASE_REG MPU_REG(0xE000ED9CUL)
#define ATTR_REG MPU_REG(0xE000EDA0UL)
#define BASE_MASK 0xFFFFFFE0UL
#define FIRST_STATIC 4U
#define STATIC_COUNT 4U
#define SHCSR_REG MPU_REG(0xE000ED24UL)
#define ICSR_REG MPU_REG(0xE000ED04UL)
#define TASK_LIMIT ((uint32_t)configPROTECTED_KERNEL_OBJECT_POOL_SIZE)
#define STOP_LIMIT 3U

typedef struct
{
    uint32_t base;
    uint32_t attr;
} region_t;

/* FreeRTOS V11.3.1 wrapper v2 uses one-based external object IDs.
 * Refuse to silently omit additional ACL words on a larger profile. */
SAFETY_STATIC_ASSERT(sizeof(((xMPU_SETTINGS *)0)->ulAccessControlList) == sizeof(uint32_t), acl_one_word);
SAFETY_STATIC_ASSERT(portSTACK_REGION == 3U, an386_stack_slot);
#if portTOTAL_NUM_REGIONS_IN_TCB != 4U
#error "AN386 requires exactly four task MPU slots"
#endif

/* Pinned single-core ARM_CM4_MPU port. Read the scheduler identity only.
 * All map pointers used by IRQ8 come from the sealed registration table. */
extern TaskHandle_t volatile pxCurrentTCB;

#if configUSE_PORT_OPTIMISED_TASK_SELECTION != 1
#error "AN386 scheduler monitor requires a ready bitmap"
#endif
#define LIST_COUNT (configMAX_PRIORITIES + 3U)
SAFETY_STATIC_ASSERT(TASK_LIMIT < 32U, task_mask_width);

typedef struct
{
    TaskHandle_t handle;
    volatile UBaseType_t *priority;
    ListItem_t *item;
} task_view_t;

typedef struct
{
    UBaseType_t priority;
    task_view_t live;
    TaskHandle_t external;
    uint32_t self_mask;
    uint32_t ipc_id;
    uint32_t ipc_mask;
    uint32_t privilege;
    const void *storage;
    uintptr_t stack;
    uintptr_t end;
    const volatile xMPU_SETTINGS *settings;
    xMPU_REGION_REGISTERS saved[FIRST_STATIC];
} task_map_t;

static struct
{
    List_t *lists[LIST_COUNT];
    volatile UBaseType_t *bitmap;
    volatile UBaseType_t *total;
    volatile UBaseType_t *paused;
    uint32_t ctrl;
    region_t regions[STATIC_COUNT];
    task_map_t tasks[TASK_LIMIT];
    uint32_t count;
} expected;
static task_view_t created[TASK_LIMIT];
static uint32_t created_count;
static uint32_t expected_crc;
/* Mutable only through mps2_acl_set. Codewords differ in all 32 bits. */
static volatile uint32_t acl_mode[TASK_LIMIT];
static bool initialized;
static volatile struct
{
    uint32_t count;
    uint32_t timestamp_ms;
    region_t observed;
    TaskHandle_t task;
} faults[FIRST_STATIC + STATIC_COUNT];

/* Wrapper v2 returns object indices to applications. Retain kernel handles
 * from traceTASK_CREATE, including idle, without casting StaticTask_t. */
void mps2_task_created(TaskHandle_t task, volatile UBaseType_t *priority,
                       ListItem_t *item, List_t *ready, List_t *delay1,
                       List_t *delay2, List_t *suspended, volatile UBaseType_t *bitmap,
                       volatile UBaseType_t *total, volatile UBaseType_t *paused)
{
    if (initialized || (task == NULL) || (created_count >= TASK_LIMIT))
    {
        osr_boot_test_fail();
    }
    if (created_count == 0U)
    {
        for (uint32_t i = 0U; i < configMAX_PRIORITIES; ++i)
        {
            expected.lists[i] = &ready[i];
        }
        expected.lists[configMAX_PRIORITIES] = delay1;
        expected.lists[configMAX_PRIORITIES + 1U] = delay2;
        expected.lists[configMAX_PRIORITIES + 2U] = suspended;
        expected.bitmap = bitmap;
        expected.total = total;
        expected.paused = paused;
    }
    created[created_count].handle = task;
    created[created_count].priority = priority;
    created[created_count].item = item;
    created_count++;
}

static bool available(const void *storage, uintptr_t start, uintptr_t end)
{
    bool valid = true;
    for (uint32_t i = 0U; i < expected.count; i++)
    {
        const task_map_t *other = &expected.tasks[i];
        if ((other->storage == storage) || ((start < other->end) && (end > other->stack)))
        {
            valid = false;
            break;
        }
    }
    return valid;
}

bool mps2_mpu_register_task(const StaticTask_t *tcb, StackType_t *stack,
                            configSTACK_DEPTH_TYPE depth, const MemoryRegion_t *regions,
                            TaskHandle_t self, uint32_t ipc_id, UBaseType_t priority)
{
    const uintptr_t id = (uintptr_t)self;
    bool registered = false;
    if (!initialized && (tcb != NULL) && (stack != NULL) && (depth != 0U) &&
        (expected.count < TASK_LIMIT) && (priority < configMAX_PRIORITIES))
    {
        const uintptr_t start = (uintptr_t)stack;
        if (depth <= ((UINTPTR_MAX - start) / sizeof(*stack)))
        {
            const uintptr_t end = start + (depth * sizeof(*stack));
            if (available(tcb, start, end) && (id <= TASK_LIMIT) && (ipc_id <= TASK_LIMIT) &&
                ((regions == NULL) == (id == 0U)) &&
                ((ipc_id == 0U) || ((id != 0U) && (ipc_id != id))))
            {
                /* Derive policy from the descriptor, never from live RBAR. */
                static xMPU_SETTINGS scratch;
                vPortStoreTaskMPUSettings(&scratch, regions, stack, depth);
                task_map_t *map = &expected.tasks[expected.count];
                map->priority = priority;
                map->external = self;
                map->self_mask = (id == 0U) ? 0U : (1U << (id - 1U));
                map->privilege = (id == 0U) ? portTASK_IS_PRIVILEGED_FLAG : 0U;
                map->ipc_id = ipc_id;
                map->ipc_mask = (ipc_id == 0U) ? 0U : (1U << (ipc_id - 1U));
                map->storage = tcb;
                map->stack = start;
                map->end = end;
                for (uint32_t i = 0U; i < FIRST_STATIC; i++)
                {
                    map->saved[i] = scratch.xRegion[i];
                }
                expected.count++;
                registered = true;
            }
        }
    }
    return registered;
}

static bool acl_valid(uint32_t index)
{
    const task_map_t *map = &expected.tasks[index];
    const uint32_t mode = acl_mode[index];
    const uint32_t wanted = map->self_mask | (map->ipc_mask & mode);
    return ((mode == 0U) || (mode == UINT32_MAX)) &&
           (map->settings->ulAccessControlList[0] == wanted) &&
           ((map->settings->ulTaskFlags & portTASK_IS_PRIVILEGED_FLAG) == map->privilege);
}

/* Fixed priorities and ACLs do not change during a context switch. Check even when the MPU
 * register comparison must wait for PendSV to finish. */
static bool task_fields_valid(void)
{
    bool valid = true;
    for (uint32_t i = 0U; i < expected.count; ++i)
    {
        if (!acl_valid(i) || (*expected.tasks[i].live.priority != expected.tasks[i].priority))
        {
            valid = false;
            break;
        }
    }
    return valid;
}

/* Every link is untrusted. Resolve it by equality only, then read the
 * registered item. Each successful step consumes a distinct task bit. */
static const task_map_t *claim_item(const volatile ListItem_t *node, uint32_t *seen)
{
    const task_map_t *match = NULL;
    for (uint32_t i = 0U; i < expected.count; ++i)
    {
        const uint32_t bit = 1UL << i;
        if ((expected.tasks[i].live.item == node) && ((*seen & bit) == 0U))
        {
            *seen |= bit;
            match = &expected.tasks[i];
            break;
        }
    }
    return match;
}

static bool item_valid(const task_map_t *map, uint32_t index, const volatile void *previous)
{
    const volatile ListItem_t *item = map->live.item;
    return (item->pxPrevious == previous) && (item->pvOwner == map->live.handle) &&
           (item->pxContainer == expected.lists[index]) &&
           ((index >= configMAX_PRIORITIES) || (map->priority == index));
}

static bool list_valid(uint32_t index, uint32_t *seen)
{
    const volatile List_t *list = expected.lists[index];
    const volatile void *end = &list->xListEnd;
    const volatile void *previous = end;
    const volatile ListItem_t *node = list->xListEnd.pxNext;
    bool cursor = (list->pxIndex == end);
    bool valid = true;
    uint32_t count = 0U;
    while (node != end)
    {
        const task_map_t *map = claim_item(node, seen);
        if ((map == NULL) || !item_valid(map, index, previous))
        {
            valid = false;
            break;
        }
        const volatile ListItem_t *item = map->live.item;
        if (list->pxIndex == item)
        {
            cursor = true;
        }
        previous = item;
        node = item->pxNext;
        ++count;
    }
    return valid && cursor && (list->xListEnd.pxPrevious == previous) &&
           (list->uxNumberOfItems == count) && (list->xListEnd.xItemValue == portMAX_DELAY);
}

/* This fixed profile has no deletion, priority inheritance or migration.
 * Both delay lists are checked by address, independent of tick rollover. */
static bool scheduler_valid(void)
{
    uint32_t seen = 0U;
    UBaseType_t bitmap = 0U;
    bool running = false;
    bool valid = true;
    for (uint32_t i = 0U; i < LIST_COUNT; ++i)
    {
        if (!list_valid(i, &seen))
        {
            valid = false;
            break;
        }
        const volatile List_t *list = expected.lists[i];
        if ((i < configMAX_PRIORITIES) && (list->uxNumberOfItems != 0U))
        {
            bitmap |= 1UL << i;
            running = false;
            for (uint32_t j = 0U; j < expected.count; ++j)
            {
                const task_view_t *live = &expected.tasks[j].live;
                if ((live->handle == pxCurrentTCB) && (live->item->pxContainer == list))
                {
                    running = true;
                }
            }
        }
    }
    return valid && (seen == ((1UL << expected.count) - 1U)) &&
           (*expected.total == expected.count) && (*expected.bitmap == bitmap) && running;
}

static safety_status_t scheduler_sample(void)
{
    safety_status_t result = SAFETY_ERR_MPU_TRANSITION;
    const uint32_t shcsr = SHCSR_REG;
    if ((shcsr & (1UL << 10U)) == 0U)
    {
        if (scheduler_valid())
        {
            result = SAFETY_OK;
        }
        else
        {
            /* IRQ8 may interrupt SysTick, SVC or a suspended scheduler
             * between unlink and insert, or precede a pending switch. */
            const uint32_t active = shcsr & ((1UL << 11U) | (1UL << 7U));
            const uint32_t pending = ICSR_REG & (1UL << 28U);
            if ((active | pending | *expected.paused) == 0U)
            {
                result = SAFETY_ERR_STATE;
            }
        }
    }
    return result;
}

static bool saved_map_valid(uint32_t index)
{
    const task_map_t *map = &expected.tasks[index];
    bool valid = true;
    for (uint32_t i = 0U; i < FIRST_STATIC; i++)
    {
        const volatile xMPU_REGION_REGISTERS *slot = &map->settings->xRegion[i];
        if ((slot->ulRegionBaseAddress != map->saved[i].ulRegionBaseAddress) ||
            (slot->ulRegionAttribute != map->saved[i].ulRegionAttribute))
        {
            valid = false;
            break;
        }
    }
    return valid;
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
        if (!saved_map_valid(i))
        {
            match = NULL;
            break;
        }
        if (map->live.handle == active)
        {
            const uintptr_t syscall = (uintptr_t)map->settings->xSystemCallStackInfo.ulSystemCallStackBuffer;
            const uintptr_t limit = syscall + (configSYSTEM_CALL_STACK_SIZE * sizeof(uint32_t));
            if (((psp >= map->stack) && (psp < map->end)) || ((psp >= syscall) && (psp < limit)))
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

bool mps2_acl_set(safety_ss_t *state, TaskHandle_t target, bool grant)
{
    bool changed = false;
    bool intact = initialized && (expected_crc == map_crc());
    if (intact)
    {
        for (uint32_t i = 0U; i < expected.count; ++i)
        {
            const task_map_t *map = &expected.tasks[i];
            if ((map->external == target) && (map->ipc_id != 0U))
            {
                /* BASEPRI does not mask IRQ8. Keep the suspension check,
                 * write and readback together, leaving the CRC outside. */
                uint32_t mask;
                __asm__ volatile("mrs %0, primask\n\tcpsid i" : "=r"(mask) :: "memory");
                intact = acl_valid(i);
                if (intact && (eTaskGetState(target) == eSuspended))
                {
                    if (grant)
                    {
                        vGrantAccessToKernelObject(target, (int32_t)map->ipc_id);
                        acl_mode[i] = UINT32_MAX;
                    }
                    else
                    {
                        vRevokeAccessToKernelObject(target, (int32_t)map->ipc_id);
                        acl_mode[i] = 0U;
                    }
                    intact = acl_valid(i);
                    changed = intact;
                }
                __asm__ volatile("dsb\n\tmsr primask, %0\n\tisb" :: "r"(mask) : "memory");
                break;
            }
        }
    }
    if (!intact)
    {
        (void)safety_ss_enter(state, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
    }
    return changed;
}

#ifdef OSR_TEST_ACL_FAULT
/* The publisher is the first registration in these isolated images. */
volatile uint32_t *osr_acl_fault_word(void)
{
#if OSR_TEST_ACL_FAULT == 3
    return &xTaskGetMPUSettings(expected.tasks[0].live.handle)->ulTaskFlags;
#elif OSR_TEST_ACL_FAULT == 4
    return &xTaskGetMPUSettings(NULL)->ulAccessControlList[0];
#elif OSR_TEST_ACL_FAULT == 5
    return &acl_mode[0];
#elif OSR_TEST_ACL_FAULT == 6
    return &expected.tasks[0].self_mask;
#else
    return &xTaskGetMPUSettings(expected.tasks[0].live.handle)->ulAccessControlList[0];
#endif
}
#endif

#ifdef OSR_TEST_MPU_SHADOW
/* Test image only. Leave the seal and live hardware intact. */
void osr_corrupt_mpu_shadow(void);
void osr_corrupt_mpu_shadow(void)
{
    expected.regions[0].attr ^= portMPU_REGION_EXECUTE_NEVER;
}
#endif

#ifdef OSR_TEST_SCHEDULER
/* One isolated verifier image per mutation. IRQ8 is the only consumer
 * between this write and reset. Index 0 is the probe, 1 the verifier. */
void osr_scheduler_inject(void)
{
#if defined(OSR_SCHED_priority)
    *expected.tasks[1].live.priority ^= 1U;
#elif defined(OSR_SCHED_dormant)
    *expected.tasks[0].live.priority = configMAX_PRIORITIES;
#elif defined(OSR_SCHED_total)
    *expected.total ^= 1U;
#elif defined(OSR_SCHED_bitmap)
    *expected.bitmap ^= 1U;
#elif defined(OSR_SCHED_count)
    expected.lists[2]->uxNumberOfItems = UINT32_MAX;
#elif defined(OSR_SCHED_cursor)
    expected.lists[2]->pxIndex = NULL;
#elif defined(OSR_SCHED_tail)
    expected.lists[2]->xListEnd.pxPrevious = NULL;
#elif defined(OSR_SCHED_sentinel)
    expected.lists[2]->xListEnd.xItemValue ^= 1U;
#elif defined(OSR_SCHED_link)
    expected.lists[2]->xListEnd.pxNext = NULL;
#elif defined(OSR_SCHED_cycle)
    expected.tasks[1].live.item->pxNext = expected.tasks[1].live.item;
#elif defined(OSR_SCHED_previous)
    expected.tasks[1].live.item->pxPrevious = NULL;
#elif defined(OSR_SCHED_owner)
    expected.tasks[1].live.item->pvOwner = NULL;
#elif defined(OSR_SCHED_container)
    expected.tasks[1].live.item->pxContainer = NULL;
#elif defined(OSR_SCHED_wronglist)
    (void)uxListRemove(expected.tasks[1].live.item);
    vListInsertEnd(expected.lists[1], expected.tasks[1].live.item);
#elif defined(OSR_SCHED_missing)
    (void)uxListRemove(expected.tasks[1].live.item);
#elif defined(OSR_SCHED_current)
    pxCurrentTCB = NULL;
#elif defined(OSR_SCHED_impersonate)
    pxCurrentTCB = expected.tasks[2].live.handle;
#else
#error "Missing scheduler injection"
#endif
}
#endif

#ifdef OSR_TEST_MPU_MATRIX
void osr_toggle_priority(void)
{
    *created[0].priority ^= 1U;
}

void osr_toggle_bitmap(void)
{
    *expected.bitmap ^= 1U;
}

void osr_set_mpu_type(uint32_t value)
{
    TYPE_REG = value;
}

void osr_set_registration_counts(uint32_t registered, uint32_t observed)
{
    expected.count = registered;
    created_count = observed;
}
#endif

static region_t read_selected(void)
{
    region_t region;
#if defined(OSR_TEST_MPU_MATRIX) && !defined(OSR_TEST_MATRIX_HOOK)
    osr_before_mpu_read();
#endif
    region.base = BASE_REG & BASE_MASK;
    region.attr = ATTR_REG;
    return region;
}

static bool bind_task(uint32_t index)
{
    task_map_t *map = &expected.tasks[index];
    bool valid = false;
    for (uint32_t i = 0U; i < created_count; i++)
    {
        if (map->storage == created[i].handle)
        {
            map->live = created[i];
            map->settings = xTaskGetMPUSettings(map->live.handle);
            valid = saved_map_valid(index) && acl_valid(index);
            break;
        }
    }
    return valid;
}

#ifdef OSR_TEST_SAVED_MPU
bool mps2_corrupt_saved_stack(const StaticTask_t *storage)
{
    bool changed = false;
    for (uint32_t i = 0U; i < expected.count; i++)
    {
        const task_map_t *map = &expected.tasks[i];
        if ((map->storage == storage) && (map->live.handle != pxCurrentTCB))
        {
            xMPU_SETTINGS *settings = xTaskGetMPUSettings(map->live.handle);
            settings->xRegion[0].ulRegionAttribute ^= portMPU_REGION_EXECUTE_NEVER;
            changed = !saved_map_valid(i);
            break;
        }
    }
    return changed;
}
#endif

bool mps2_mpu_monitor_init(void)
{
    bool valid = !initialized && (((TYPE_REG >> 8U) & 0xffU) == 8U) &&
                 ((CTRL_REG & 1U) != 0U) && (expected.count != 0U) &&
                 (expected.count == created_count) && (created_count <= TASK_LIMIT);
    if (valid)
    {
        for (uint32_t i = 0U; i < expected.count; i++)
        {
            if (!bind_task(i))
            {
                valid = false;
                break;
            }
        }
    }
    if (valid)
    {
        valid = task_fields_valid() && scheduler_valid();
    }
    if (valid)
    {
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
    }
    return valid;
}

uint32_t mps2_mpu_fault_count(uint32_t region)
{
    return (region < (FIRST_STATIC + STATIC_COUNT)) ? faults[region].count : 0U;
}

static safety_status_t check_regions(safety_ss_t *state, uint32_t now_ms, const task_map_t *task)
{
    const uint32_t saved = SELECT_REG;
    safety_ss_level_t requested = SAFETY_SS_LEVEL0_NORMAL;
    for (uint32_t i = 0U; i < (FIRST_STATIC + STATIC_COUNT); i++)
    {
        SELECT_REG = i;
        const region_t actual = read_selected();
        region_t target;
        if (i < FIRST_STATIC)
        {
            /* FreeRTOS stores stack first, then configurable slots 0..2. */
            const xMPU_REGION_REGISTERS *slot = &task->saved[(i == portSTACK_REGION) ? 0U : (i + 1U)];
            target.base = slot->ulRegionBaseAddress & BASE_MASK;
            target.attr = slot->ulRegionAttribute;
        }
        else
        {
            target = expected.regions[i - FIRST_STATIC];
        }
        if ((actual.base == target.base) && (actual.attr == target.attr))
        {
            continue;
        }
        faults[i].task = task->live.handle;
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
#if defined(OSR_TEST_MPU_STUCK) || defined(OSR_TEST_MATRIX_HOOK)
        osr_mpu_after_write(i);
#endif
        const region_t restored = read_selected();
        if ((restored.base != target.base) || (restored.attr != target.attr))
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
        else
        {
            /* Keep the higher level requested by an earlier slot. */
        }
    }
    SELECT_REG = saved;
    safety_status_t status = SAFETY_OK;
    if (requested != SAFETY_SS_LEVEL0_NORMAL)
    {
        if (requested > safety_ss_get_level(state))
        {
            (void)safety_ss_enter(state, requested);
        }
        status = (requested == SAFETY_SS_LEVEL3_EMERGENCY_RESET) ?
            SAFETY_ERR_STATE : SAFETY_ERR_INTEGRITY;
    }
    return status;
}

safety_status_t mps2_mpu_monitor_check(safety_ss_t *state, uint32_t now_ms)
{
    static bool deferred;
    safety_status_t status = SAFETY_ERR_STATE;
    safety_status_t sample = SAFETY_ERR_STATE;
    if (initialized && (expected_crc == map_crc()) && task_fields_valid())
    {
        sample = scheduler_sample();
    }
    if (sample == SAFETY_ERR_STATE)
    {
        (void)safety_ss_enter(state, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
    }
    else if (sample == SAFETY_ERR_MPU_TRANSITION)
    {
        /* Never repair an intermediate map during a PendSV switch. */
        if (deferred)
        {
            (void)safety_ss_enter(state, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
        }
        else
        {
            deferred = true;
            status = SAFETY_ERR_MPU_TRANSITION;
        }
    }
    else
    {
        deferred = false;
        const task_map_t *task = active_map();
        if ((CTRL_REG != expected.ctrl) || (task == NULL))
        {
            (void)safety_ss_enter(state, SAFETY_SS_LEVEL3_EMERGENCY_RESET);
        }
        else
        {
            status = check_regions(state, now_ms, task);
        }
    }
    return status;
}
