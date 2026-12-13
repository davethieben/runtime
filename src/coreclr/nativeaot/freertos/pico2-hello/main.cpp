#include <stdio.h>
#include <stdlib.h>

#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "FreeRTOS.h"
#include "task.h"
#include "rom_guard.h"

// The NativeAOT bootstrapper's main(), renamed in CMakeLists.txt. The rename drops main's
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

int main(void)
{
    crash_log_init();
    // An idle UART line is high, but the RX pad resets with a pull-down and the SDK leaves it.
    // With nothing wired to RX, the UART reads the low line as a break and queues a 0x00 that
    // turns up at the start of the first Console.ReadLine.
    gpio_pull_up(PICO_DEFAULT_UART_RX_PIN);
    stdio_init_all();
    printf("pico2_hello booted, usb connected: %d\n", stdio_usb_connected());

    xTaskCreate(run_managed_main, "managed", MANAGED_TASK_STACK_BYTES / sizeof(StackType_t),
                NULL, tskIDLE_PRIORITY + 1, NULL);
    vTaskStartScheduler();

    // vTaskStartScheduler only returns if it couldn't allocate the idle task.
    printf("vTaskStartScheduler returned\n");
    for (;;)
    {
    }
}
