#include <stdio.h>

#include "pico/runtime.h"
#include "pico/stdlib.h"
#include "pico/stdio_usb.h"

#include "nativeaot_host.h"
#include "flash_guard.h"
#include "rom_guard.h"

void crash_log_init(void);

// The host runs this on Main's task, on core 0, before managed Main.
void nativeaot_board_before_main(void)
{
    // Make null dereferences fault from the first managed instruction on (fault_handler.c).
    // From here, native code that needs the bootrom has to go through rom_guard.h.
    rom_guard_lock();

    // ILC keeps MethodTables and string literals in flash, so make a write to one fault
    // (flash_guard.h).
    flash_guard_lock();

    // Both locks only cover the calling core. Core 1 locks itself (lock_core1).
}

// Core 1 starts when vTaskStartScheduler launches it, and the SDK runs its per-core
// initializers there before FreeRTOS schedules anything on it. Lock it down here, the way
// nativeaot_board_before_main locks core 0, so every task that runs there is covered. Core 0
// runs these at boot too, but it still needs the bootrom then.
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

int main(void)
{
    crash_log_init();
    // An idle UART line is high, but the RX pad resets with a pull-down and the SDK leaves it.
    // With nothing wired to RX, the UART reads the low line as a break and queues a 0x00 that
    // turns up at the start of the first Console.ReadLine.
    gpio_pull_up(PICO_DEFAULT_UART_RX_PIN);
    stdio_init_all();
    printf("pico2_hello booted, usb connected: %d\n", stdio_usb_connected());

    nativeaot_host_start("pico2_hello");
}
