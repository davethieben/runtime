#include <stdio.h>

#include "pico/stdlib.h"
#include "FreeRTOS.h"
#include "task.h"

// The NativeAOT bootstrapper's main(), renamed in CMakeLists.txt. The rename drops main's
// implicit C linkage, so this file has to be C++ to match the mangled name.
int nativeaot_main(int argc, char* argv[]);

// Managed code runs on this task's stack, so give it more room than a typical C task.
#define MANAGED_TASK_STACK_BYTES (16 * 1024)

static void run_managed_main(void* unused)
{
    (void)unused;
    static char program_name[] = "pico2_hello";
    char* argv[] = { program_name, nullptr };

    printf("starting managed Main\n");
    int exit_code = nativeaot_main(1, argv);
    printf("managed Main returned %d\n", exit_code);

    for (;;)
    {
        vTaskDelay(portMAX_DELAY);
    }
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
    stdio_init_all();

    xTaskCreate(run_managed_main, "managed", MANAGED_TASK_STACK_BYTES / sizeof(StackType_t),
                NULL, tskIDLE_PRIORITY + 1, NULL);
    vTaskStartScheduler();

    // vTaskStartScheduler only returns if it couldn't allocate the idle task.
    for (;;)
    {
    }
}
