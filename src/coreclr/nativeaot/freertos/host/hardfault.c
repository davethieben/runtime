// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// The HardFault handler: stops on stack overflows, turns faults in managed code into managed
// exceptions, has the runtime emulate the double precision VFP instructions a single precision
// FPU doesn't have, and hands everything else to the board. See nativeaot_host.h.
//
// Null dereferences in managed code only reach PalFreeRTOS_HandleFault if reads near address 0
// fault as precise bus faults, which is chip specific (nativeaot_board_before_main). With the
// other fault handlers off, as they are out of reset, every fault escalates to HardFault.

#include <stdbool.h>
#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"

#include "PalFreeRTOS.h"
#include "nativeaot_host.h"

#define SCB_CFSR (*(volatile uint32_t*)0xE000ED28)
#define SCB_HFSR (*(volatile uint32_t*)0xE000ED2C)
#define SCB_BFAR (*(volatile uint32_t*)0xE000ED38)
#define CFSR_PRECISERR  (1u << 9)
#define CFSR_BFARVALID  (1u << 15)
#define CFSR_UNDEFINSTR (1u << 16)
#define CFSR_STKOF      (1u << 20)

static bool is_precise_data_fault(uint32_t cfsr)
{
    const uint32_t precise_data_fault = CFSR_PRECISERR | CFSR_BFARVALID;
    return (cfsr & precise_data_fault) == precise_data_fault;
}

// The status bits are write-one-to-clear; clear them so the next fault reads cleanly.
static void clear_fault_status(uint32_t cfsr)
{
    SCB_CFSR = cfsr;
    SCB_HFSR = SCB_HFSR;
}

void __attribute__((used)) nativeaot_host_dispatch_fault(uint32_t* frame, uint32_t exc_return)
{
    uint32_t cfsr = SCB_CFSR;
    if ((cfsr & CFSR_STKOF) != 0 && (exc_return & NATIVEAOT_EXC_RETURN_THREAD_MODE) != 0)
    {
        // A task went below its stack limit. That's fatal, like a stack overflow in any .NET
        // process. Checked first because the core couldn't push the frame either, so frame
        // points at stale stack contents.
        nativeaot_board_stack_overflow(pcTaskGetName(NULL));
    }

    if (is_precise_data_fault(cfsr) && PalFreeRTOS_HandleFault(frame, SCB_BFAR))
    {
        // The frame now resumes in the runtime's exception throw.
        clear_fault_status(cfsr);
        return;
    }

    if ((cfsr & CFSR_UNDEFINSTR) != 0 && PalFreeRTOS_EmulateDoubleInstruction(frame, exc_return))
    {
        // A double precision VFP instruction, which the FPU doesn't have. Its result is in the
        // task's registers and the frame resumes after it.
        clear_fault_status(cfsr);
        return;
    }

    // Only returns if the board fixed the cause.
    nativeaot_board_handle_fault(frame, exc_return, cfsr);
    clear_fault_status(cfsr);
}

// Passes the stacked exception frame (from whichever stack was in use) and EXC_RETURN to
// nativeaot_host_dispatch_fault, and returns from the exception if that returns.
void __attribute__((naked)) nativeaot_host_hardfault(void)
{
    __asm volatile(
        "tst lr, #4\n"
        "ite eq\n"
        "mrseq r0, msp\n"
        "mrsne r0, psp\n"
        "mov r1, lr\n"
        "push {r4, lr}\n"   // r4 only keeps the stack 8-byte aligned
        "bl nativeaot_host_dispatch_fault\n"
        "pop {r4, pc}\n");
}
