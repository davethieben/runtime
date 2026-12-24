#include <stdio.h>
#include <stdlib.h>

#include "pico/runtime.h"
#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "FreeRTOS.h"
#include "task.h"
#include "flash_guard.h"
#include "rom_guard.h"

// The NativeAOT bootstrapper's main(), which the runtime build renames on FreeRTOS
// (src/coreclr/nativeaot/Bootstrap/base/CMakeLists.txt). The rename drops main's
// implicit C linkage, so this file has to be C++ to match the mangled name.
int nativeaot_main(int argc, char* argv[]);

extern "C" void crash_log_init(void);

// Managed code runs on this task's stack, so give it more room than a typical C task.
#define MANAGED_TASK_STACK_BYTES (16 * 1024)

static void run_managed_main(void* unused)
{
    (void)unused;
    static char program_name[] = "pico2_hello";
    char* argv[] = { program_name, nullptr };

    printf("starting managed Main\n");

    // Make null dereferences fault from the first managed instruction on (fault_handler.c).
    // From here, native code that needs the bootrom has to go through rom_guard.h.
    rom_guard_lock();
    
    // ILC keeps MethodTables and string literals in flash, so make a write to one fault
    // (flash_guard.h).
    flash_guard_lock();

    // Both locks only cover the calling core, which is why this task starts on core 0. Core 1
    // locks itself (lock_core1). From here it can run on either core, and so can the tasks the
    // runtime starts, which take their cores from it.
    vTaskCoreAffinitySet(NULL, tskNO_AFFINITY);

    int exit_code = nativeaot_main(1, argv);
    printf("managed Main returned %d\n", exit_code);

    // Like a process ending. crash_log.c saves the log and reboots into BOOTSEL.
    exit(exit_code);
}

void vApplicationStackOverflowHook(TaskHandle_t task, char* task_name)
{
    (void)task;
    printf("stack overflow in task %s\n", task_name);
    __asm volatile("bkpt #0");
    for (;;)
    {
    }
}

// Core 1 starts when vTaskStartScheduler launches it, and the SDK runs its per-core
// initializers there before FreeRTOS schedules anything on it. Lock it down here, the way
// run_managed_main locks core 0, so every task that runs there is covered. Core 0 runs these
// at boot too, but it still needs the bootrom then.
static void lock_core1(void)
{
    if (get_core_num() == 1)
    {
        rom_guard_lock();
        flash_guard_lock();
    }
}

// After the SDK's own per-core initializers, which use the bootrom.
PICO_RUNTIME_INIT_FUNC_PER_CORE(lock_core1, "11000");

// One heap, one lock. heap_3 suspends the scheduler around FreeRTOS's own mallocs, so if the
// SDK's malloc mutex guarded the rest, a task in heap_3 that found the mutex taken would wait
// with the scheduler suspended, which FreeRTOS asserts on. With that mutex off
// (PICO_USE_MALLOC_MUTEX=0 in CMakeLists.txt), every malloc suspends the scheduler instead.
// That covers both cores: the SMP kernel holds a spinlock while the scheduler is suspended, so
// a malloc on the other core waits for it. Before the scheduler starts there's one thread, and
// FreeRTOS calls made then leave interrupts masked, so it's skipped.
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

int main(void)
{
    crash_log_init();
    // An idle UART line is high, but the RX pad resets with a pull-down and the SDK leaves it.
    // With nothing wired to RX, the UART reads the low line as a break and queues a 0x00 that
    // turns up at the start of the first Console.ReadLine.
    gpio_pull_up(PICO_DEFAULT_UART_RX_PIN);
    stdio_init_all();
    printf("pico2_hello booted, usb connected: %d\n", stdio_usb_connected());

    // The runtime's threads run at tskIDLE_PRIORITY + 1, which Thread.Priority reports as
    // Normal (see PalFreeRTOSGlue.c), so Main's task starts there too, on core 0 until it has
    // locked that core down.
    xTaskCreateAffinitySet(run_managed_main, "managed", MANAGED_TASK_STACK_BYTES / sizeof(StackType_t),
                           NULL, tskIDLE_PRIORITY + 1, 1 << 0, NULL);
    vTaskStartScheduler();

    // vTaskStartScheduler only returns if it couldn't allocate the idle task.
    printf("vTaskStartScheduler returned\n");
    for (;;)
    {
    }
}
