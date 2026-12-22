// See rom_guard.h.

#include <stdbool.h>
#include <stddef.h>

#include "pico.h"
#include "hardware/sync.h"
#include "hardware/regs/accessctrl.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/sio.h"
#include "rom_guard.h"

#define ACCESSCTRL_ROM_REG (*(volatile uint32_t*)(ACCESSCTRL_BASE + ACCESSCTRL_ROM_OFFSET))

#define SCB_ICSR (*(volatile uint32_t*)0xE000ED04)
#define ICSR_PENDSVSET (1u << 28)

// ACCESSCTRL_ROM lists who may use the ROM. Locked leaves out core 0; everyone else (the
// debugger included) keeps access.
#define ROM_ACCESS_LOCKED (ACCESSCTRL_ROM_BITS & ~ACCESSCTRL_ROM_CORE0_BITS)
#define ROM_ACCESS_OPEN   ACCESSCTRL_ROM_BITS

static void set_rom_access(uint32_t access)
{
    ACCESSCTRL_ROM_REG = ACCESSCTRL_PASSWORD_BITS | access;
}

void rom_guard_lock(void)
{
    set_rom_access(ROM_ACCESS_LOCKED);
}

rom_guard_state_t rom_guard_begin(void)
{
    rom_guard_state_t state;
    state.interrupts = save_and_disable_interrupts();
    state.rom_access = ACCESSCTRL_ROM_REG & ACCESSCTRL_ROM_BITS;
    set_rom_access(ROM_ACCESS_OPEN);
    return state;
}

void rom_guard_end(rom_guard_state_t state)
{
    set_rom_access(state.rom_access);
    restore_interrupts(state.interrupts);
}

void rom_guard_open_from_interrupt(void)
{
    set_rom_access(ROM_ACCESS_OPEN);
    SCB_ICSR = ICSR_PENDSVSET;
}

// FreeRTOS's PendSV handler, which does its context switches. PendSV is the lowest priority
// exception, so it runs after every other handler is done and before the core returns to a
// task; locking the ROM here closes it again after rom_guard_open_from_interrupt. Only core 0
// does that, since only core 0 is locked out: ACCESSCTRL_ROM is shared, and a context switch
// on core 1 would otherwise close the ROM under core 0 in the middle of a flash write. Naked,
// and only touching r0/r1 (already stacked), because FreeRTOS's handler expects the registers
// and EXC_RETURN exactly as exception entry left them.
void __attribute__((naked)) __wrap_PendSV_Handler(void)
{
    __asm volatile(
        "ldr r0, =%c0\n"
        "ldr r0, [r0]\n"
        "cbnz r0, 1f\n"
        "ldr r0, =%c1\n"
        "ldr r1, =%c2\n"
        "str r1, [r0]\n"
        "1:\n"
        "b __real_PendSV_Handler\n"
        ".ltorg\n"
        :
        : "i"(SIO_BASE + SIO_CPUID_OFFSET), "i"(ACCESSCTRL_BASE + ACCESSCTRL_ROM_OFFSET),
          "i"(ACCESSCTRL_PASSWORD_BITS | ROM_ACCESS_LOCKED));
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
