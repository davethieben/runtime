// See rom_guard.h.

#include <stdbool.h>
#include <stddef.h>

#include "pico.h"
#include "hardware/address_mapped.h"
#include "hardware/sync.h"
#include "hardware/regs/accessctrl.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/sio.h"
#include "hardware/structs/accessctrl.h"
#include "rom_guard.h"

#define SCB_ICSR (*(volatile uint32_t*)0xE000ED04)
#define ICSR_PENDSVSET (1u << 28)

// ACCESSCTRL_ROM lists who may use the ROM, with a bit for each core (core 1's is the next one
// up from core 0's). Both cores share the register, so each one only sets or clears its own
// bit, through the register's atomic set and clear aliases. Everyone else (the debugger
// included) keeps access.
static uint32_t this_core_rom_bit(void)
{
    return ACCESSCTRL_ROM_CORE0_BITS << get_core_num();
}

static void lock_this_core(void)
{
    hw_clear_bits(&accessctrl_hw->rom, ACCESSCTRL_PASSWORD_BITS | this_core_rom_bit());
}

static void open_this_core(void)
{
    hw_set_bits(&accessctrl_hw->rom, ACCESSCTRL_PASSWORD_BITS | this_core_rom_bit());
}

void rom_guard_lock(void)
{
    lock_this_core();
}

void rom_guard_unlock_all(void)
{
    accessctrl_hw->rom = ACCESSCTRL_PASSWORD_BITS | ACCESSCTRL_ROM_BITS;
}

rom_guard_state_t rom_guard_begin(void)
{
    rom_guard_state_t state;
    state.interrupts = save_and_disable_interrupts();
    state.rom_access = accessctrl_hw->rom & this_core_rom_bit();
    open_this_core();
    return state;
}

void rom_guard_end(rom_guard_state_t state)
{
    if (state.rom_access == 0)
    {
        lock_this_core();
    }

    restore_interrupts(state.interrupts);
}

void rom_guard_open_from_interrupt(void)
{
    open_this_core();
    SCB_ICSR = ICSR_PENDSVSET;
}

// FreeRTOS's PendSV handler, which does its context switches. PendSV is the lowest priority
// exception, so it runs after every other handler is done and before the core returns to a
// task; locking the ROM here closes it again after rom_guard_open_from_interrupt. Like
// lock_this_core, it only clears this core's bit, so a context switch on one core can't close
// the ROM under the other in the middle of a flash write. Naked, and only touching r0/r1
// (already stacked), because FreeRTOS's handler expects the registers and EXC_RETURN exactly
// as exception entry left them.
void __attribute__((naked)) __wrap_PendSV_Handler(void)
{
    __asm volatile(
        "ldr r0, =%c0\n"        // this core's number, from SIO CPUID
        "ldr r0, [r0]\n"
        "movs r1, %1\n"         // ACCESSCTRL_ROM_CORE0_BITS shifted up to this core's bit
        "lsls r1, r1, r0\n"
        "movt r1, %2\n"         // the password, in the top half
        "ldr r0, =%c3\n"        // ACCESSCTRL_ROM's clear alias
        "str r1, [r0]\n"
        "b __real_PendSV_Handler\n"
        ".ltorg\n"
        :
        : "i"(SIO_BASE + SIO_CPUID_OFFSET), "i"(ACCESSCTRL_ROM_CORE0_BITS),
          "i"(ACCESSCTRL_PASSWORD_BITS >> 16),
          "i"(ACCESSCTRL_BASE + ACCESSCTRL_ROM_OFFSET + REG_ALIAS_CLR_BITS));
}

//
// SDK functions that call into the bootrom, wrapped with the linker's --wrap (see
// CMakeLists.txt). The flash functions want interrupts off anyway.
//

void __real_flash_range_erase(uint32_t flash_offs, size_t count);
void __wrap_flash_range_erase(uint32_t flash_offs, size_t count)
{
    rom_guard_state_t state = rom_guard_begin();
    __real_flash_range_erase(flash_offs, count);
    rom_guard_end(state);
}

void __real_flash_range_program(uint32_t flash_offs, const uint8_t* data, size_t count);
void __wrap_flash_range_program(uint32_t flash_offs, const uint8_t* data, size_t count)
{
    rom_guard_state_t state = rom_guard_begin();
    __real_flash_range_program(flash_offs, data, count);
    rom_guard_end(state);
}

void __real_flash_flush_cache(void);
void __wrap_flash_flush_cache(void)
{
    rom_guard_state_t state = rom_guard_begin();
    __real_flash_flush_cache();
    rom_guard_end(state);
}

void __real_flash_do_cmd_cs(const uint8_t* txbuf, uint8_t* rxbuf, size_t count, unsigned int cs);
void __wrap_flash_do_cmd_cs(const uint8_t* txbuf, uint8_t* rxbuf, size_t count, unsigned int cs)
{
    rom_guard_state_t state = rom_guard_begin();
    __real_flash_do_cmd_cs(txbuf, rxbuf, count, cs);
    rom_guard_end(state);
}

// Calls flash_do_cmd_cs from inside the SDK's object file, where --wrap doesn't reach.
void __real_flash_get_unique_id(uint8_t* id_out);
void __wrap_flash_get_unique_id(uint8_t* id_out)
{
    rom_guard_state_t state = rom_guard_begin();
    __real_flash_get_unique_id(id_out);
    rom_guard_end(state);
}

// TinyUSB reads address 0 on every endpoint 0 (control) transfer: endpoint 0 has no control
// register, so its pointer is NULL and the read lands in the ROM. USB stdio runs it from
// whichever task is printing, so open the ROM around it there. In interrupt handlers the
// fault handler takes care of it.
void __real_tud_task_ext(uint32_t timeout_ms, bool in_isr);
void __wrap_tud_task_ext(uint32_t timeout_ms, bool in_isr)
{
    if (__get_current_exception() != 0)
    {
        __real_tud_task_ext(timeout_ms, in_isr);
        return;
    }

    rom_guard_state_t state = rom_guard_begin();
    __real_tud_task_ext(timeout_ms, in_isr);
    rom_guard_end(state);
}

// Reboots into BOOTSEL. reset_usb_boot() calls the first; picotool's reset request and the
// 1200 baud reset call the second. Neither returns.

void __attribute__((noreturn)) __real_rom_reset_usb_boot(uint32_t usb_activity_gpio_pin_mask, uint32_t disable_interface_mask);
void __attribute__((noreturn)) __wrap_rom_reset_usb_boot(uint32_t usb_activity_gpio_pin_mask, uint32_t disable_interface_mask)
{
    rom_guard_begin();
    __real_rom_reset_usb_boot(usb_activity_gpio_pin_mask, disable_interface_mask);
}

void __attribute__((noreturn)) __real_rom_reset_usb_boot_extra(int usb_activity_gpio_pin, uint32_t disable_interface_mask, bool usb_activity_gpio_pin_active_low);
void __attribute__((noreturn)) __wrap_rom_reset_usb_boot_extra(int usb_activity_gpio_pin, uint32_t disable_interface_mask, bool usb_activity_gpio_pin_active_low)
{
    rom_guard_begin();
    __real_rom_reset_usb_boot_extra(usb_activity_gpio_pin, disable_interface_mask, usb_activity_gpio_pin_active_low);
}
