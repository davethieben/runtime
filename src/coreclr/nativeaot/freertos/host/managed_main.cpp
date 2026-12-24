// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// Runs managed Main in a FreeRTOS task, and guards newlib's malloc for the runtime's threads.
// See nativeaot_host.h.

#include <stdio.h>
#include <stdlib.h>

#include "FreeRTOS.h"
#include "task.h"

#include "nativeaot_host.h"

// The NativeAOT bootstrapper's main(), which the runtime build renames on FreeRTOS
// (src/coreclr/nativeaot/Bootstrap/base/CMakeLists.txt). The rename drops main's
// implicit C linkage, so this file has to be C++ to match the mangled name.
int nativeaot_main(int argc, char* argv[]);

// Bytes of stack for Main's task. Managed code runs on it, so it gets more room than a typical C
// task. The app's build can define its own size, like the glue's NATIVEAOT_TASK_STACK_SIZE for
// the runtime's other threads.
#ifndef NATIVEAOT_MAIN_TASK_STACK_SIZE
#define NATIVEAOT_MAIN_TASK_STACK_SIZE (16 * 1024)
#endif

#define USE_CORE_AFFINITY ((configNUMBER_OF_CORES > 1) && (configUSE_CORE_AFFINITY == 1))

static void run_managed_main(void* program_name)
{
    char* argv[] = { static_cast<char*>(program_name), nullptr };

    printf("starting managed Main\n");

    nativeaot_board_before_main();

#if USE_CORE_AFFINITY
    // The board has locked this core down, so from here this task can run on any core, and so
    // can the tasks the runtime starts, which take their cores from it.
    vTaskCoreAffinitySet(NULL, tskNO_AFFINITY);
#endif

    int exit_code = nativeaot_main(1, argv);
    printf("managed Main returned %d\n", exit_code);

    // Like a process ending. What happens next is up to the board's _exit (the Pico 2 sample
    // saves its crash log and reboots into BOOTSEL).
    exit(exit_code);
}

extern "C" void nativeaot_host_start(char* program_name)
{
    // The runtime's threads run at tskIDLE_PRIORITY + 1, which Thread.Priority reports as
    // Normal (see PalFreeRTOSGlue.c), so Main's task starts there too, on core 0 until the
    // board has locked that core down.
    const configSTACK_DEPTH_TYPE stack_depth = NATIVEAOT_MAIN_TASK_STACK_SIZE / sizeof(StackType_t);
#if USE_CORE_AFFINITY
    xTaskCreateAffinitySet(run_managed_main, "managed", stack_depth, program_name, tskIDLE_PRIORITY + 1, 1 << 0, NULL);
#else
    xTaskCreate(run_managed_main, "managed", stack_depth, program_name, tskIDLE_PRIORITY + 1, NULL);
#endif
    vTaskStartScheduler();

    // vTaskStartScheduler only returns if it couldn't allocate the idle task.
    printf("vTaskStartScheduler returned\n");
    for (;;)
    {
    }
}

extern "C" void vApplicationStackOverflowHook(TaskHandle_t task, char* task_name)
{
    (void)task;
    printf("stack overflow in task %s\n", task_name);
    __asm volatile("bkpt #0");
    for (;;)
    {
    }
}

// One heap, one lock. The runtime's threads call malloc, so newlib needs a lock around it, and
// heap_3 suspends the scheduler around FreeRTOS's own mallocs. If a mutex guarded the rest, a
// task in heap_3 that found the mutex taken would wait with the scheduler suspended, which
// FreeRTOS asserts on. So every malloc suspends the scheduler instead, and any lock the C
// library or the board's SDK adds has to be off (the Pico SDK's is, with
// PICO_USE_MALLOC_MUTEX=0). That covers every core: the SMP kernel holds a spinlock while the
// scheduler is suspended, so a malloc on another core waits for it. Before the scheduler
// starts there's one thread, and FreeRTOS calls made then leave interrupts masked, so it's
// skipped.
static bool scheduler_started(void)
{
    return xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED;
}

extern "C" void __malloc_lock(struct _reent* reent)
{
    (void)reent;
    if (scheduler_started())
    {
        vTaskSuspendAll();
    }
}

extern "C" void __malloc_unlock(struct _reent* reent)
{
    (void)reent;
    if (scheduler_started())
    {
        xTaskResumeAll();
    }
}
