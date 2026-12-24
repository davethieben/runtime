// The RP2350's side of fault handling. The host's HardFault handler (host/hardfault.c in the
// runtime package) hands faults in managed code to the runtime and emulates double precision
// instructions; the rest come here. This file reopens the bootrom for interrupt handlers that
// touch it, explains the faults the ROM and flash guards cause, and hands everything to the
// crash log.
//
// NativeAOT counts on reads near address 0 faulting, and ILC doesn't emit null checks for
// small field offsets. On the RP2350, address 0 is the bootrom, so those reads just succeed
// unless rom_guard.h has locked the core out of it. Then they're precise bus faults (escalated
// to HardFault), which the host's handler passes to the runtime.

#include <stdbool.h>
#include <stdint.h>

#include "hardware/structs/scb.h"

#include "nativeaot_host.h"
#include "flash_guard.h"
#include "rom_guard.h"

// MMFSR bits, which the SDK only defines as a whole field.
#define CFSR_DACCVIOL  (1u << 1)
#define CFSR_MMARVALID (1u << 7)

void __attribute__((noreturn)) crash_log_hardfault(const uint32_t* frame, uint32_t exc_return, const char* reason);
void __attribute__((noreturn)) crash_log_stack_overflow(const char* task_name);

static bool is_locked_rom_access(const uint32_t* frame, uint32_t cfsr)
{
    const uint32_t precise_data_fault = M33_CFSR_BFSR_PRECISERR_BITS | M33_CFSR_BFSR_BFARVALID_BITS;
    if ((cfsr & precise_data_fault) == precise_data_fault)
    {
        return scb_hw->bfar < ROM_GUARD_ROM_END;
    }

    return (cfsr & M33_CFSR_BFSR_IBUSERR_BITS) != 0 && frame[NATIVEAOT_FRAME_PC] < ROM_GUARD_ROM_END;
}

// The MPU region flash_guard.h sets up only allows reads, so a data access violation inside it
// is a write.
static bool is_flash_write(uint32_t cfsr)
{
    const uint32_t data_access_violation = CFSR_DACCVIOL | CFSR_MMARVALID;
    return (cfsr & data_access_violation) == data_access_violation
        && scb_hw->mmfar >= FLASH_GUARD_BASE && scb_hw->mmfar < FLASH_GUARD_END;
}

void nativeaot_board_handle_fault(uint32_t* frame, uint32_t exc_return, uint32_t cfsr)
{
    bool locked_rom_access = is_locked_rom_access(frame, cfsr);
    if (locked_rom_access && (exc_return & NATIVEAOT_EXC_RETURN_THREAD_MODE) == 0)
    {
        // An interrupt handler touched the bootrom (TinyUSB does on every control transfer).
        // Open it and retry; it's locked again before any task, and so any managed code, runs.
        rom_guard_open_from_interrupt();
        return;
    }

    const char* reason = NULL;
    if (locked_rom_access)
    {
        reason = "native code in a task used the bootrom while it was locked; wrap the call in rom_guard_begin/end (rom_guard.h)";
    }
    else if (is_flash_write(cfsr))
    {
        reason = "something wrote to flash, which flash_guard.h makes read-only; ILC keeps MethodTables and string literals there, so check for a lock on a literal (App/App.csproj)";
    }

    // Writing the crash log to flash and rebooting both run bootrom code. This never returns,
    // so the state isn't needed.
    rom_guard_begin();
    crash_log_hardfault(frame, exc_return, reason);
}

void nativeaot_board_stack_overflow(const char* task_name)
{
    rom_guard_begin();
    crash_log_stack_overflow(task_name);
}

// The SDK's vector table entry for HardFault. A plain branch leaves lr and the stack pointers
// as exception entry set them, which the host's handler reads.
void __attribute__((naked)) isr_hardfault(void)
{
    __asm volatile("b nativeaot_host_hardfault\n");
}
