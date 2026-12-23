// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

//
// FreeRTOS glue for the NativeAOT runtime (see PalFreeRTOS.h).
//
// This file isn't part of the runtime library. The app compiles it next to its own
// FreeRTOSConfig.h, so the runtime doesn't depend on any one app's kernel config.
//
// Build options the app can define:
//   NATIVEAOT_GC_HEAP_SIZE      Bytes set aside for the GC heap, including the GC's card and
//                               brick tables and the handle table. 128 KB gives a 64 KB small
//                               object segment, 224 KB a 128 KB one, and sizes in between
//                               leave the difference unused (see get_valid_segment_size in
//                               gc.cpp). Defaults to 128 KB. Size it for your board.
//   NATIVEAOT_GC_HEAP_SECTION   Linker section for the GC heap, e.g. a PSRAM section on boards
//                               that have it. Defaults to .bss.
//   NATIVEAOT_FROZEN_HEAP_SIZE  Bytes for CoreLib's frozen object heap, which holds the
//                               RuntimeType objects GetType() makes at run time (16 bytes each
//                               on 32-bit). Defaults to 2 KB. Running out is a fail fast.
//   NATIVEAOT_TASK_STACK_SIZE   Stack bytes for tasks the runtime starts (finalizer, GC, and
//                               managed threads), and the most a managed thread gets even if it
//                               asks for more. Defaults to 8 KB.
//   NATIVEAOT_TLS_INDEX         FreeRTOS thread-local storage slot used for emulated TLS.
//                               Defaults to 0.
//
// It also provides two things GCC's bare-metal runtime gets wrong for a multitasking runtime:
//   - __emutls_get_address: libgcc's version keeps one copy of each thread-local variable
//     for the whole program when there's no threading library, so every task would share
//     the runtime's current-thread state.
//   - 64-bit __sync_* atomics: ARMv8-M has no LDREXD/STREXD, so GCC emits library calls.
//

#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "event_groups.h"
#include "semphr.h"
#include "timers.h"

#include "PalFreeRTOS.h"

#ifndef NATIVEAOT_GC_HEAP_SIZE
#define NATIVEAOT_GC_HEAP_SIZE (128 * 1024)
#endif

#ifndef NATIVEAOT_FROZEN_HEAP_SIZE
#define NATIVEAOT_FROZEN_HEAP_SIZE (2 * 1024)
#endif

#ifndef NATIVEAOT_TASK_STACK_SIZE
#define NATIVEAOT_TASK_STACK_SIZE (8 * 1024)
#endif

#ifndef NATIVEAOT_TLS_INDEX
#define NATIVEAOT_TLS_INDEX 0
#endif

#if configNUM_THREAD_LOCAL_STORAGE_POINTERS <= NATIVEAOT_TLS_INDEX
#error "NativeAOT needs a FreeRTOS thread-local storage slot: raise configNUM_THREAD_LOCAL_STORAGE_POINTERS."
#endif

#if configRECORD_STACK_HIGH_ADDRESS != 1 || configUSE_TRACE_FACILITY != 1
#error "NativeAOT reads task stack bounds: set configRECORD_STACK_HIGH_ADDRESS and configUSE_TRACE_FACILITY to 1."
#endif

#if configUSE_EVENT_GROUPS == 0 || configUSE_RECURSIVE_MUTEXES == 0
#error "NativeAOT needs event groups and recursive mutexes."
#endif

#if configUSE_TIMERS != 1 || INCLUDE_xTimerPendFunctionCall != 1 || INCLUDE_vTaskSuspend != 1
#error "NativeAOT deletes ended tasks from the timer task: set configUSE_TIMERS, INCLUDE_xTimerPendFunctionCall and INCLUDE_vTaskSuspend to 1."
#endif

#if !defined(portHAS_ARMV8M_MAIN_EXTENSION) || configENABLE_MPU != 0 || configENABLE_TRUSTZONE != 0
#error "NativeAOT reads switched-out tasks' registers the way the ARMv8-M ports save them without the MPU or TrustZone: use one of those ports and set configENABLE_MPU and configENABLE_TRUSTZONE to 0."
#endif

#if configNUMBER_OF_CORES > 1 && INCLUDE_xTaskGetIdleTaskHandle != 1
#error "NativeAOT stops threads running on other cores, but not idle tasks: set INCLUDE_xTaskGetIdleTaskHandle to 1."
#endif

#if INCLUDE_uxTaskPriorityGet != 1 || INCLUDE_vTaskPrioritySet != 1
#error "NativeAOT checks the calling task's priority when it yields and implements Thread.Priority: set INCLUDE_uxTaskPriorityGet and INCLUDE_vTaskPrioritySet to 1."
#endif

// Every thread the runtime starts runs at this priority, which is also Thread.Priority's Normal.
#define RUNTIME_TASK_PRIORITY (tskIDLE_PRIORITY + 1)

// The GC treats committed memory as 4 KB pages, so keep the heap page aligned.
#ifdef NATIVEAOT_GC_HEAP_SECTION
static uint8_t s_gcHeap[NATIVEAOT_GC_HEAP_SIZE] __attribute__((aligned(4096), section(NATIVEAOT_GC_HEAP_SECTION)));
#else
static uint8_t s_gcHeap[NATIVEAOT_GC_HEAP_SIZE] __attribute__((aligned(4096)));
#endif

void* PalFreeRTOS_GetGCHeap(size_t* pSize)
{
    *pSize = sizeof(s_gcHeap);
    return s_gcHeap;
}

static uint8_t s_frozenHeap[NATIVEAOT_FROZEN_HEAP_SIZE] __attribute__((aligned(8)));

void* PalFreeRTOS_GetFrozenHeap(size_t* pSize)
{
    *pSize = sizeof(s_frozenHeap);
    return s_frozenHeap;
}

static bool IsSchedulerRunning(void)
{
    return xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED;
}

// Before the scheduler starts there's only one thread of execution, and the ARM ports leave
// interrupts masked after a critical section until the scheduler starts. So skip locking then.
void PalFreeRTOS_EnterCritical(void)
{
    if (IsSchedulerRunning())
    {
        taskENTER_CRITICAL();
    }
}

void PalFreeRTOS_ExitCritical(void)
{
    if (IsSchedulerRunning())
    {
        taskEXIT_CRITICAL();
    }
}

//
// Stopping tasks. With the scheduler suspended, no core switches tasks in or out, so a task
// that's switched out stays that way with its registers saved. A task another core is running
// has nothing saved, though, so it gets suspended first: vTaskSuspend has that core switch it
// out, and the task doesn't come back until vTaskResume.
//

#if configNUMBER_OF_CORES > 1
// Two tasks suspending each other this way would both stay suspended, each waiting for the
// other to resume it, so they take turns.
static SemaphoreHandle_t s_evictionLock;
// Whether PalFreeRTOS_SuspendTask had to suspend its task, for PalFreeRTOS_ResumeTask.
static bool s_taskWasEvicted;

// The core running `task`, or -1. It can't change while the scheduler is suspended.
static BaseType_t GetRunningCore(TaskHandle_t task)
{
    for (BaseType_t core = 0; core < configNUMBER_OF_CORES; core++)
    {
        if (xTaskGetCurrentTaskHandleForCore(core) == task)
        {
            return core;
        }
    }

    return -1;
}

static bool IsIdleTask(TaskHandle_t task)
{
    for (BaseType_t core = 0; core < configNUMBER_OF_CORES; core++)
    {
        if (xTaskGetIdleTaskHandleForCore(core) == task)
        {
            return true;
        }
    }

    return false;
}

// Gets `task` off `core`, which is running it, and keeps it off until vTaskResume. Called and
// returns with the scheduler suspended; the scheduler has to run in between so that core can
// switch tasks. The kernel marks the task as no longer running before the switch is done, so
// this waits for the core's current task to change instead. The core saves the task's
// registers before that.
static void Evict(TaskHandle_t task, BaseType_t core)
{
    vTaskSuspend(task);
    xTaskResumeAll();
    while (xTaskGetCurrentTaskHandleForCore(core) == task)
    {
    }
    vTaskSuspendAll();
}
#endif

bool PalFreeRTOS_Initialize(void)
{
#if configNUMBER_OF_CORES > 1
    s_evictionLock = xSemaphoreCreateMutex();
    return s_evictionLock != NULL;
#else
    return true;
#endif
}

int32_t PalFreeRTOS_GetCoreCount(void)
{
#if configNUMBER_OF_CORES > 1 && configUSE_CORE_AFFINITY == 1
    if (IsSchedulerRunning())
    {
        return __builtin_popcount(vTaskCoreAffinityGet(NULL) & ((1u << configNUMBER_OF_CORES) - 1));
    }
#endif
    return configNUMBER_OF_CORES;
}

void PalFreeRTOS_SuspendTask(void* task)
{
#if configNUMBER_OF_CORES > 1
    xSemaphoreTake(s_evictionLock, portMAX_DELAY);
    vTaskSuspendAll();
    // Only a running task gets suspended: vTaskSuspend takes a waiting task off the list it's
    // waiting on, so it would wake up early once resumed.
    BaseType_t core = GetRunningCore((TaskHandle_t)task);
    s_taskWasEvicted = core >= 0;
    if (s_taskWasEvicted)
    {
        Evict((TaskHandle_t)task, core);
    }
#else
    vTaskSuspendAll();
#endif
}

void PalFreeRTOS_ResumeTask(void* task)
{
    xTaskResumeAll();
#if configNUMBER_OF_CORES > 1
    if (s_taskWasEvicted)
    {
        vTaskResume((TaskHandle_t)task);
    }
    xSemaphoreGive(s_evictionLock);
#endif
}

// A context switch takes the kernel's spinlocks, which are barriers. So switching out the task
// another core is running makes that task's earlier writes visible here, and whatever it reads
// once it's back sees this core's writes, which is what Windows' FlushProcessWriteBuffers
// promises. An idle task can't be suspended, and doesn't run any code that would need this.
void PalFreeRTOS_FlushProcessWriteBuffers(void)
{
#if configNUMBER_OF_CORES > 1
    if (IsSchedulerRunning())
    {
        xSemaphoreTake(s_evictionLock, portMAX_DELAY);
        vTaskSuspendAll();
        for (BaseType_t core = 0; core < configNUMBER_OF_CORES; core++)
        {
            TaskHandle_t task = xTaskGetCurrentTaskHandleForCore(core);
            if (task != xTaskGetCurrentTaskHandle() && !IsIdleTask(task))
            {
                Evict(task, core);
                vTaskResume(task);
            }
        }
        xTaskResumeAll();
        xSemaphoreGive(s_evictionLock);
    }
#endif
    __sync_synchronize();
}

// Bit 4 of EXC_RETURN is clear when the core stacked s0-s15 and FPSCR too.
#define EXC_RETURN_STANDARD_FRAME 0x10u

void PalFreeRTOS_GetSavedRegisters(void* task, PalFreeRTOS_SavedRegisters* pRegisters)
{
    configASSERT(task != xTaskGetCurrentTaskHandle());

    // pxTopOfStack comes first in every TCB, which the ports count on too. Below the frame the
    // core stacked, the PendSV handler (portasm.c) saved PSPLIM, EXC_RETURN and r4-r11, with
    // s16-s31 between those and the frame if the task was using the FPU.
    uint32_t* pSaved = *(uint32_t**)task;
    uint32_t excReturn = pSaved[1];
    bool usedFpu = (excReturn & EXC_RETURN_STANDARD_FRAME) == 0;

    pRegisters->pR4ToR11 = pSaved + 2;
    pRegisters->pS16ToS31 = usedFpu ? pSaved + 10 : NULL;
    pRegisters->pExceptionFrame = usedFpu ? pSaved + 26 : pSaved + 10;
}

uint64_t PalFreeRTOS_GetTickCount64(void)
{
    // The tick count wraps at 32 bits; track the high half across wraps. Callers poll
    // often enough (GC, timers) that we never miss a whole wrap.
    static uint32_t s_lastTicks;
    static uint32_t s_wraps;

    PalFreeRTOS_EnterCritical();
    uint32_t ticks = (uint32_t)xTaskGetTickCount();
    if (ticks < s_lastTicks)
    {
        s_wraps++;
    }
    s_lastTicks = ticks;
    uint64_t ticks64 = ((uint64_t)s_wraps << 32) | ticks;
    PalFreeRTOS_ExitCritical();

    return ticks64 * 1000 / configTICK_RATE_HZ;
}

uint32_t PalFreeRTOS_GetTickRateHz(void)
{
    return configTICK_RATE_HZ;
}

void PalFreeRTOS_Sleep(uint32_t milliseconds)
{
    if (!IsSchedulerRunning())
    {
        return;
    }

    TickType_t ticks = pdMS_TO_TICKS(milliseconds);
    vTaskDelay(ticks > 0 ? ticks : 1);
}

// taskYIELD only gives way to equal or higher priorities. A task an app raised above the
// runtime's threads would never let them run that way, and CoreLib counts on a yield doing
// that (Thread.Start waits for the new thread with Thread.Yield), so it blocks for a tick
// instead. Everyone else keeps the cheap yield: blocking costs up to a tick every time.
void PalFreeRTOS_Yield(void)
{
    if (!IsSchedulerRunning())
    {
        return;
    }

    if (uxTaskPriorityGet(NULL) > RUNTIME_TASK_PRIORITY)
    {
        vTaskDelay(1);
    }
    else
    {
        taskYIELD();
    }
}

void* PalFreeRTOS_GetCurrentTask(void)
{
    return IsSchedulerRunning() ? xTaskGetCurrentTaskHandle() : NULL;
}

void PalFreeRTOS_GetCurrentTaskStackBounds(void** ppStackLow, void** ppStackHigh)
{
    *ppStackLow = NULL;
    *ppStackHigh = NULL;
    if (!IsSchedulerRunning())
    {
        return;
    }

    TaskStatus_t status;
    vTaskGetInfo(NULL, &status, pdFALSE, eRunning);
    *ppStackLow = status.pxStackBase;
    // pxEndOfStack is the last usable word; the runtime wants the exclusive upper bound.
    *ppStackHigh = status.pxEndOfStack + 1;
}

typedef struct
{
    uint32_t (*pCallback)(void*);
    void* pContext;
} TaskStart;

static void FreeEmutls(void);

static void DeleteTask(void* pTask, uint32_t unused)
{
    (void)unused;
    vTaskDelete((TaskHandle_t)pTask);
}

static void RunTask(void* pParameter)
{
    TaskStart start = *(TaskStart*)pParameter;
    vPortFree(pParameter);

    start.pCallback(start.pContext);

    // Only managed threads end, and they've detached from the runtime by now.
    FreeEmutls();

    // A task that deletes itself gets its stack and TCB freed by the idle task, which never
    // runs while the app stays busy, so a loop that starts and joins threads runs out of heap.
    // Deleting it from another task frees them right away. The timer task may get to it
    // before the suspend.
    xTimerPendFunctionCall(DeleteTask, xTaskGetCurrentTaskHandle(), 0, portMAX_DELAY);
    vTaskSuspend(NULL);
}

bool PalFreeRTOS_CreateTask(uint32_t (*pCallback)(void*), void* pContext, const char* pName, size_t stackSize)
{
    // Bigger requests get the default too. CoreLib asks for 256 KB for some thread pool
    // threads, which a desktop OS commits as the stack grows but a task needs up front.
    if (stackSize == 0 || stackSize > NATIVEAOT_TASK_STACK_SIZE)
    {
        stackSize = NATIVEAOT_TASK_STACK_SIZE;
    }

    TaskStart* pStart = (TaskStart*)pvPortMalloc(sizeof(TaskStart));
    if (pStart == NULL)
    {
        return false;
    }

    pStart->pCallback = pCallback;
    pStart->pContext = pContext;

#if configNUMBER_OF_CORES > 1 && configUSE_CORE_AFFINITY == 1
    // A new task can run on the same cores as the task that started it, so an app that pins
    // the runtime's first task to some cores keeps all of the runtime's tasks there.
    UBaseType_t coreAffinity = vTaskCoreAffinityGet(NULL);
    BaseType_t created = xTaskCreateAffinitySet(RunTask, pName, stackSize / sizeof(StackType_t), pStart,
                                                RUNTIME_TASK_PRIORITY, coreAffinity, NULL);
#else
    BaseType_t created = xTaskCreate(RunTask, pName, stackSize / sizeof(StackType_t), pStart,
                                     RUNTIME_TASK_PRIORITY, NULL);
#endif
    if (created != pdPASS)
    {
        vPortFree(pStart);
        return false;
    }

    return true;
}

// Thread.Priority's values, Lowest (0) to Highest (4), are one FreeRTOS priority apart, with
// Normal at RUNTIME_TASK_PRIORITY. FreeRTOS has nothing below the idle priority, so Lowest and
// BelowNormal both get it with the default RUNTIME_TASK_PRIORITY, and read back as BelowNormal.
#define THREAD_PRIORITY_LOWEST 0
#define THREAD_PRIORITY_NORMAL 2
#define THREAD_PRIORITY_HIGHEST 4

bool PalFreeRTOS_SetTaskPriority(void* task, int32_t priority)
{
    int32_t taskPriority = (int32_t)RUNTIME_TASK_PRIORITY + priority - THREAD_PRIORITY_NORMAL;
    if (taskPriority < (int32_t)tskIDLE_PRIORITY)
    {
        taskPriority = tskIDLE_PRIORITY;
    }
    if (taskPriority > configMAX_PRIORITIES - 1)
    {
        taskPriority = configMAX_PRIORITIES - 1;
    }

    vTaskPrioritySet((TaskHandle_t)task, (UBaseType_t)taskPriority);
    return true;
}

int32_t PalFreeRTOS_GetTaskPriority(void* task)
{
    // The base priority, so a task that holds a mutex a higher priority task is waiting for
    // doesn't report the priority it temporarily inherited.
    int32_t priority = (int32_t)uxTaskBasePriorityGet((TaskHandle_t)task) - (int32_t)RUNTIME_TASK_PRIORITY + THREAD_PRIORITY_NORMAL;
    if (priority < THREAD_PRIORITY_LOWEST)
    {
        priority = THREAD_PRIORITY_LOWEST;
    }
    if (priority > THREAD_PRIORITY_HIGHEST)
    {
        priority = THREAD_PRIORITY_HIGHEST;
    }

    return priority;
}

//
// Events
//

#define EVENT_SIGNALED_BIT ((EventBits_t)1)

typedef struct
{
    EventGroupHandle_t group;
    bool manualReset;
} Event;

void* PalFreeRTOS_CreateEvent(bool manualReset, bool initialState)
{
    Event* pEvent = (Event*)pvPortMalloc(sizeof(Event));
    if (pEvent == NULL)
    {
        return NULL;
    }

    pEvent->group = xEventGroupCreate();
    if (pEvent->group == NULL)
    {
        vPortFree(pEvent);
        return NULL;
    }

    pEvent->manualReset = manualReset;
    if (initialState)
    {
        xEventGroupSetBits(pEvent->group, EVENT_SIGNALED_BIT);
    }

    return pEvent;
}

void PalFreeRTOS_DeleteEvent(void* pEvent)
{
    vEventGroupDelete(((Event*)pEvent)->group);
    vPortFree(pEvent);
}

void PalFreeRTOS_SetEvent(void* pEvent)
{
    xEventGroupSetBits(((Event*)pEvent)->group, EVENT_SIGNALED_BIT);
}

void PalFreeRTOS_ResetEvent(void* pEvent)
{
    xEventGroupClearBits(((Event*)pEvent)->group, EVENT_SIGNALED_BIT);
}

bool PalFreeRTOS_WaitEvent(void* pEvent, uint32_t timeoutMilliseconds)
{
    Event* pThis = (Event*)pEvent;
    TickType_t ticks = timeoutMilliseconds == UINT32_MAX ? portMAX_DELAY : pdMS_TO_TICKS(timeoutMilliseconds);

    // Auto-reset events clear the bit as they wake a waiter. Unlike Win32, an event group
    // wakes every waiter at once, but the runtime never has more than one waiter on these.
    EventBits_t bits = xEventGroupWaitBits(pThis->group, EVENT_SIGNALED_BIT,
                                           pThis->manualReset ? pdFALSE : pdTRUE, pdTRUE, ticks);
    return (bits & EVENT_SIGNALED_BIT) != 0;
}

//
// Mutexes
//

void* PalFreeRTOS_CreateMutex(void)
{
    return xSemaphoreCreateRecursiveMutex();
}

void PalFreeRTOS_DeleteMutex(void* pMutex)
{
    vSemaphoreDelete((SemaphoreHandle_t)pMutex);
}

// Before the scheduler starts there's one thread, and there's no current task to own the
// mutex, so these do nothing.
void PalFreeRTOS_AcquireMutex(void* pMutex)
{
    if (IsSchedulerRunning())
    {
        xSemaphoreTakeRecursive((SemaphoreHandle_t)pMutex, portMAX_DELAY);
    }
}

void PalFreeRTOS_ReleaseMutex(void* pMutex)
{
    if (IsSchedulerRunning())
    {
        xSemaphoreGiveRecursive((SemaphoreHandle_t)pMutex);
    }
}

//
// Emulated TLS, per FreeRTOS task. Matches libgcc's __emutls_object layout.
//

typedef struct
{
    uintptr_t size;
    uintptr_t align;
    union
    {
        uintptr_t index;    // 1-based, 0 until first use
        void* ptr;
    } loc;
    void* templ;
} EmutlsObject;

typedef struct
{
    uintptr_t count;
    void* data[];
} EmutlsArray;

static uintptr_t s_emutlsObjectCount;
static EmutlsArray* s_preSchedulerEmutls;

static EmutlsArray* GrowEmutlsArray(EmutlsArray* pArray, uintptr_t minCount)
{
    uintptr_t oldCount = pArray != NULL ? pArray->count : 0;
    uintptr_t newCount = minCount + 8;

    EmutlsArray* pNew = (EmutlsArray*)pvPortMalloc(sizeof(EmutlsArray) + newCount * sizeof(void*));
    if (pNew == NULL)
    {
        abort();
    }

    pNew->count = newCount;
    memset(pNew->data, 0, newCount * sizeof(void*));
    if (pArray != NULL)
    {
        memcpy(pNew->data, pArray->data, oldCount * sizeof(void*));
        vPortFree(pArray);
    }

    return pNew;
}

// The word before each object holds the pointer malloc returned, for FreeEmutls.
static void* AllocateEmutlsObject(EmutlsObject* pObject)
{
    uintptr_t align = pObject->align > sizeof(void*) ? pObject->align : sizeof(void*);

    uint8_t* pRaw = (uint8_t*)pvPortMalloc(sizeof(void*) + align - 1 + pObject->size);
    if (pRaw == NULL)
    {
        abort();
    }

    void* pData = (void*)(((uintptr_t)pRaw + sizeof(void*) + align - 1) & ~(align - 1));
    ((void**)pData)[-1] = pRaw;
    if (pObject->templ != NULL)
    {
        memcpy(pData, pObject->templ, pObject->size);
    }
    else
    {
        memset(pData, 0, pObject->size);
    }

    return pData;
}

// GCC declares this as a builtin taking void*.
void* __emutls_get_address(void* pObjectArg)
{
    EmutlsObject* pObject = (EmutlsObject*)pObjectArg;
    uintptr_t index = __atomic_load_n(&pObject->loc.index, __ATOMIC_ACQUIRE);
    if (index == 0)
    {
        PalFreeRTOS_EnterCritical();
        index = pObject->loc.index;
        if (index == 0)
        {
            index = ++s_emutlsObjectCount;
            __atomic_store_n(&pObject->loc.index, index, __ATOMIC_RELEASE);
        }
        PalFreeRTOS_ExitCritical();
    }

    EmutlsArray* pArray = IsSchedulerRunning()
        ? (EmutlsArray*)pvTaskGetThreadLocalStoragePointer(NULL, NATIVEAOT_TLS_INDEX)
        : s_preSchedulerEmutls;

    if (pArray == NULL || pArray->count < index)
    {
        pArray = GrowEmutlsArray(pArray, index);
        if (IsSchedulerRunning())
        {
            vTaskSetThreadLocalStoragePointer(NULL, NATIVEAOT_TLS_INDEX, pArray);
        }
        else
        {
            s_preSchedulerEmutls = pArray;
        }
    }

    void* pData = pArray->data[index - 1];
    if (pData == NULL)
    {
        pData = AllocateEmutlsObject(pObject);
        pArray->data[index - 1] = pData;
    }

    return pData;
}

// Frees the calling task's thread-local variables, for a task that's about to end.
static void FreeEmutls(void)
{
    EmutlsArray* pArray = (EmutlsArray*)pvTaskGetThreadLocalStoragePointer(NULL, NATIVEAOT_TLS_INDEX);
    if (pArray == NULL)
    {
        return;
    }

    vTaskSetThreadLocalStoragePointer(NULL, NATIVEAOT_TLS_INDEX, NULL);
    for (uintptr_t i = 0; i < pArray->count; i++)
    {
        if (pArray->data[i] != NULL)
        {
            vPortFree(((void**)pArray->data[i])[-1]);
        }
    }

    vPortFree(pArray);
}

//
// 64-bit atomics
//

uint64_t __sync_val_compare_and_swap_8(volatile void* pDestination, uint64_t comparand, uint64_t exchange)
{
    volatile uint64_t* pValue = (volatile uint64_t*)pDestination;

    PalFreeRTOS_EnterCritical();
    uint64_t original = *pValue;
    if (original == comparand)
    {
        *pValue = exchange;
    }
    PalFreeRTOS_ExitCritical();

    return original;
}

uint64_t __sync_add_and_fetch_8(volatile void* pDestination, uint64_t addend)
{
    volatile uint64_t* pValue = (volatile uint64_t*)pDestination;

    PalFreeRTOS_EnterCritical();
    uint64_t result = *pValue + addend;
    *pValue = result;
    PalFreeRTOS_ExitCritical();

    return result;
}
