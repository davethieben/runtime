// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

//
// The C host for a NativeAOT app on FreeRTOS on an ARMv8-M Mainline core (Cortex-M33): the
// task that runs managed Main, the malloc lock, and the HardFault handler that hands faults in
// managed code to the runtime. The app builds it from source, like the glue, so it compiles
// against the app's FreeRTOSConfig.h. It doesn't know anything about the chip or the board. The
// board's code sets the chip up, calls nativeaot_host_start from main(), and defines the
// nativeaot_board_ hooks below. The Pico 2 sample (src/coreclr/nativeaot/freertos/pico2-hello)
// is one such board.
//
// The app's build can define NATIVEAOT_MAIN_TASK_STACK_SIZE, the bytes of stack Main's task
// gets (16 KB by default).
//

#ifndef NATIVEAOT_HOST_H
#define NATIVEAOT_HOST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

//
// Provided by the host, for the board to call.
//

// Creates the task that runs managed Main, at the priority Thread.Priority calls Normal, and
// starts the scheduler. With more than one core, the task starts on core 0 and can move to
// any core once nativeaot_board_before_main returns. program_name becomes Main's argv[0].
// Doesn't return.
void __attribute__((noreturn)) nativeaot_host_start(char* program_name);

// The HardFault handler. Put it in the board's vector table, or branch to it from the board's
// own handler without touching lr or the stack pointers, since it reads the exception frame
// and EXC_RETURN from them.
void nativeaot_host_hardfault(void);

//
// Provided by the board, for the host to call.
//

// Runs on Main's task before managed Main, pinned to core 0. This is where the board makes
// reads near address 0 fault on that core, which NativeAOT counts on to catch null
// dereferences (see PalFreeRTOS_HandleFault). Locking down the other cores is up to the
// board, before any task runs on them.
void nativeaot_board_before_main(void);

// Called by the HardFault handler for faults that neither the runtime nor the double precision
// emulation handled. frame is the exception frame the core stacked (r0-r3, r12, lr, pc, xpsr),
// exc_return is the handler's EXC_RETURN, and cfsr is the Configurable Fault Status Register.
// Returns only if the board fixed the cause, in which case the faulting instruction runs
// again. Otherwise it reports the fault and stops or resets the system.
void nativeaot_board_handle_fault(uint32_t* frame, uint32_t exc_return, uint32_t cfsr);

// Called by the HardFault handler when a task runs past its stack limit (PSPLIM, which the
// FreeRTOS port sets per task). The core couldn't stack a frame, so there isn't one to show.
void __attribute__((noreturn)) nativeaot_board_stack_overflow(const char* task_name);

// For the hooks: the index of pc in the exception frame, and the EXC_RETURN bit that's set
// when the fault interrupted a task (thread mode) and clear when it interrupted another
// exception handler.
#define NATIVEAOT_FRAME_PC 6
#define NATIVEAOT_EXC_RETURN_THREAD_MODE (1u << 3)

#ifdef __cplusplus
}
#endif

#endif // NATIVEAOT_HOST_H
