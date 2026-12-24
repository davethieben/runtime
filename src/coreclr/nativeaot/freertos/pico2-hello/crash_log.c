// Crash log for debugging without a probe.
//
// Everything printed also goes into a RAM ring buffer. When the app exits (managed Main
// returns, the runtime's RhFailFast calls abort(), or the SDK panics) or takes a HardFault that
// nothing recovers from (fault_handler.c), the buffer is written to the last flash sector and the board reboots into BOOTSEL, so the next
// build loads without a replug. The log goes to flash because the bootrom clears SRAM on the
// way into BOOTSEL.
//
// Read it back from BOOTSEL with:
//   picotool save -r 0x103ff000 0x10400000 crash_log.bin

#include <stdio.h>
#include <stdint.h>

#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "pico/multicore.h"
#include "pico/stdio/driver.h"
#include "hardware/flash.h"
#include "hardware/structs/m33_eppb.h"
#include "hardware/sync.h"
#include "hardware/timer.h"

#include "rom_guard.h"

#define CRASH_LOG_FLASH_OFFSET (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE)

// Only core 0 saves the log: it can park core 1 in the bootrom's wait loop before it writes
// flash, and there's no such place for core 0, which boots the app again when it comes out of
// reset. So a crash on core 1 hands off to core 0 with an NMI, which core 0 takes even with
// interrupts off. Nothing else uses TIMER1's last alarm; core 1 raises its interrupt by
// forcing it, and only core 0 routes it to NMI.
#define CORE1_CRASH_ALARM 3u
#define CORE1_CRASH_IRQ TIMER_ALARM_IRQ_NUM(timer1_hw, CORE1_CRASH_ALARM)

static char s_log[FLASH_SECTOR_SIZE];
static uint32_t s_log_total;   // bytes ever written; the ring keeps the last sizeof(s_log)

static void crash_log_out_chars(const char* buf, int length)
{
    for (int i = 0; i < length; i++)
    {
        s_log[s_log_total++ % sizeof(s_log)] = buf[i];
    }
}

static stdio_driver_t s_crash_log_driver = { .out_chars = crash_log_out_chars };

static void erase_log_sector(void)
{
    uint32_t interrupts = save_and_disable_interrupts();
    flash_range_erase(CRASH_LOG_FLASH_OFFSET, FLASH_SECTOR_SIZE);
    restore_interrupts(interrupts);
}

void crash_log_init(void)
{
    // Clear the last run's log, skipping the erase when the sector is already blank.
    const uint32_t* saved = (const uint32_t*)(XIP_BASE + CRASH_LOG_FLASH_OFFSET);
    if (*saved != 0xFFFFFFFFu)
    {
        erase_log_sector();
    }

    stdio_set_driver_enabled(&s_crash_log_driver, true);

    timer_hardware_alarm_claim(timer1_hw, CORE1_CRASH_ALARM);
    eppb_hw->nmi_mask[0] |= 1u << CORE1_CRASH_IRQ;
}

static void reverse(char* start, char* end)
{
    while (start < --end)
    {
        char c = *start;
        *start++ = *end;
        *end = c;
    }
}

static void __attribute__((noreturn)) hand_off_to_core0(void)
{
    // Core 0 reads the log this core wrote, so finish those writes first.
    __dsb();
    hw_set_bits(&timer1_hw->intf, 1u << CORE1_CRASH_ALARM);
    for (;;)
    {
        // Core 0 resets this core before it writes flash.
        __wfe();
    }
}

static void __attribute__((noreturn)) save_and_reboot(void)
{
    uint32_t interrupts = save_and_disable_interrupts();
    if (get_core_num() != 0)
    {
        hand_off_to_core0();
    }

    // Rotate the ring in place so the flash copy reads oldest to newest.
    if (s_log_total > sizeof(s_log))
    {
        char* split = s_log + s_log_total % sizeof(s_log);
        reverse(s_log, split);
        reverse(split, s_log + sizeof(s_log));
        reverse(s_log, s_log + sizeof(s_log));
    }

    // Erasing and programming take flash away from code running from it, and FreeRTOS runs
    // core 1 too, so stop it first; the board reboots anyway. Core 1 restarts in the bootrom,
    // so it needs the ROM back.
    rom_guard_unlock_all();
    multicore_reset_core1();
    flash_range_erase(CRASH_LOG_FLASH_OFFSET, FLASH_SECTOR_SIZE);
    flash_range_program(CRASH_LOG_FLASH_OFFSET, (const uint8_t*)s_log, FLASH_SECTOR_SIZE);
    restore_interrupts(interrupts);

    // Give USB a moment to send what it can, in case a host has the port open.
    busy_wait_ms(500);
    reset_usb_boot(0, 0);
}

void __attribute__((noreturn)) _exit(int status)
{
    printf("exit(%d)\n", status);
    save_and_reboot();
}

// Core 0 only: a crash on core 1 (see CORE1_CRASH_ALARM). It doesn't return.
void isr_nmi(void)
{
    save_and_reboot();
}

// Called by fault_handler.c when a task runs past the bottom of its stack. There's no frame to
// print: the core had no room to save one. Like crash_log_hardfault, the caller has to open the
// ROM first.
void __attribute__((noreturn)) crash_log_stack_overflow(const char* task_name)
{
    char line[96];
    int length = snprintf(line, sizeof(line), "HardFault: stack overflow in task '%s'\n", task_name);
    crash_log_out_chars(line, length);
    save_and_reboot();
}

// Called by fault_handler.c for faults nothing could recover from, with an explanation when it
// has one. Saving the log and rebooting both run bootrom code, so the caller has to open the
// ROM first.
void __attribute__((noreturn)) crash_log_hardfault(const uint32_t* frame, uint32_t exc_return, const char* reason)
{
    // CFSR, HFSR, DFSR, MMFAR, BFAR are consecutive words in the SCB.
    const volatile uint32_t* fault_status = (const volatile uint32_t*)0xE000ED28;

    char line[192];
    int length;
    if (reason != NULL)
    {
        length = snprintf(line, sizeof(line), "HardFault: %s\n", reason);
        crash_log_out_chars(line, length);
    }

    length = snprintf(line, sizeof(line),
        "HardFault: pc=%08lx lr=%08lx xpsr=%08lx exc_return=%08lx cfsr=%08lx hfsr=%08lx mmfar=%08lx bfar=%08lx\n",
        (unsigned long)frame[6], (unsigned long)frame[5], (unsigned long)frame[7], (unsigned long)exc_return,
        (unsigned long)fault_status[0], (unsigned long)fault_status[1],
        (unsigned long)fault_status[3], (unsigned long)fault_status[4]);
    crash_log_out_chars(line, length);
    save_and_reboot();
}
