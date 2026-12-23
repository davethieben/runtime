// HardFault handling: logs stack overflows, turns null dereferences in managed code into
// NullReferenceException, has the runtime emulate the double precision VFP instructions the
// M33's FPU doesn't have, and hands everything else to the crash log.
//
// NativeAOT counts on reads near address 0 faulting, and ILC doesn't emit null checks for
// small field offsets. On the RP2350, address 0 is the bootrom, so those reads just succeed
// unless rom_guard.h has locked the core out of it. Then they're precise bus faults (escalated
// to HardFault), and a bus fault in managed code goes to the runtime
// (PalFreeRTOS_HandleFault), which turns it into a managed exception. Interrupt handlers that
// touch the locked bootrom get it opened for them (see rom_guard.h).

#include <stdbool.h>
#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"

#include "PalFreeRTOS.h"
#include "flash_guard.h"
#include "rom_guard.h"

#define SCB_CFSR (*(volatile uint32_t*)0xE000ED28)
#define SCB_HFSR (*(volatile uint32_t*)0xE000ED2C)
#define SCB_MMFAR (*(volatile uint32_t*)0xE000ED34)
#define SCB_BFAR (*(volatile uint32_t*)0xE000ED38)
#define CFSR_DACCVIOL   (1u << 1)
#define CFSR_MMARVALID  (1u << 7)
#define CFSR_IBUSERR    (1u << 8)
#define CFSR_PRECISERR  (1u << 9)
#define CFSR_BFARVALID  (1u << 15)
#define CFSR_UNDEFINSTR (1u << 16)
#define CFSR_STKOF      (1u << 20)

#define FRAME_PC 6

// EXC_RETURN bit 3: set when the fault interrupted a task (thread mode), clear when it
// interrupted another exception handler.
#define EXC_RETURN_MODE_THREAD (1u << 3)

void __attribute__((noreturn)) crash_log_hardfault(const uint32_t* frame, uint32_t exc_return, const char* reason);
void __attribute__((noreturn)) crash_log_stack_overflow(const char* task_name);

static bool is_precise_data_fault(uint32_t cfsr)
{
    const uint32_t precise_data_fault = CFSR_PRECISERR | CFSR_BFARVALID;
    return (cfsr & precise_data_fault) == precise_data_fault;
}

static bool is_locked_rom_access(const uint32_t* frame, uint32_t cfsr)
{
    if (is_precise_data_fault(cfsr))
    {
        return SCB_BFAR < ROM_GUARD_ROM_END;
    }

    return (cfsr & CFSR_IBUSERR) != 0 && frame[FRAME_PC] < ROM_GUARD_ROM_END;
}

// The MPU region flash_guard.h sets up only allows reads, so a data access violation inside it
// is a write.
static bool is_flash_write(uint32_t cfsr)
{
    const uint32_t data_access_violation = CFSR_DACCVIOL | CFSR_MMARVALID;
    return (cfsr & data_access_violation) == data_access_violation
        && SCB_MMFAR >= FLASH_GUARD_BASE && SCB_MMFAR < FLASH_GUARD_END;
}

// The status bits are write-one-to-clear; clear them so the next fault reads cleanly.
static void clear_fault_status(uint32_t cfsr)
{
    SCB_CFSR = cfsr;
    SCB_HFSR = SCB_HFSR;
}

void __attribute__((used)) fault_handler_dispatch(uint32_t* frame, uint32_t exc_return)
{
    uint32_t cfsr = SCB_CFSR;
    if ((cfsr & CFSR_STKOF) != 0 && (exc_return & EXC_RETURN_MODE_THREAD) != 0)
    {
        // A task went below its stack limit (PSPLIM, which the FreeRTOS port sets per task).
        // That's fatal, like a stack overflow in any .NET process. Checked first because the core
        // couldn't push the frame either, so frame points at stale stack contents.
        rom_guard_begin();
        crash_log_stack_overflow(pcTaskGetName(NULL));
    }

    if (is_precise_data_fault(cfsr) && PalFreeRTOS_HandleFault(frame, SCB_BFAR))
    {
        // The frame now resumes in the runtime's exception throw.
        clear_fault_status(cfsr);
        return;
    }

    if ((cfsr & CFSR_UNDEFINSTR) != 0 && PalFreeRTOS_EmulateDoubleInstruction(frame, exc_return))
    {
        // A double precision VFP instruction, which the M33's FPU doesn't have. Its result is
        // in the task's registers and the frame resumes after it.
        clear_fault_status(cfsr);
        return;
    }

    bool locked_rom_access = is_locked_rom_access(frame, cfsr);
    if (locked_rom_access && (exc_return & EXC_RETURN_MODE_THREAD) == 0)
    {
        // An interrupt handler touched the bootrom (TinyUSB does on every control transfer).
        // Open it and retry; it's locked again before any task, and so any managed code, runs.
        rom_guard_open_from_interrupt();
        clear_fault_status(cfsr);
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

// Replaces the SDK's bkpt stub. Passes the stacked exception frame (from whichever stack was
// in use) and EXC_RETURN to fault_handler_dispatch, and returns from the exception if that
// returns.
void __attribute__((naked)) isr_hardfault(void)
{
    __asm volatile(
        "tst lr, #4\n"
        "ite eq\n"
        "mrseq r0, msp\n"
        "mrsne r0, psp\n"
        "mov r1, lr\n"
        "push {r4, lr}\n"   // r4 only keeps the stack 8-byte aligned
        "bl fault_handler_dispatch\n"
        "pop {r4, pc}\n");
}
