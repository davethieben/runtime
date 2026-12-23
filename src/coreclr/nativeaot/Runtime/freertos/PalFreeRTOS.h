// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

//
// FreeRTOS glue interface.
//
// The runtime library doesn't include any FreeRTOS headers: FreeRTOSConfig.h belongs to the
// app, and a runtime built against one app's config would break the next app. Instead the
// runtime calls these functions, and the app compiles PalFreeRTOSGlue.c against its own
// FreeRTOSConfig.h. See PalFreeRTOSGlue.c for the build options the app can set.
//

#ifndef __PAL_FREERTOS_H__
#define __PAL_FREERTOS_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Memory the app set aside for the GC heap (NATIVEAOT_GC_HEAP_SIZE).
void* PalFreeRTOS_GetGCHeap(size_t* pSize);

// Memory the app set aside for CoreLib's frozen object heap (NATIVEAOT_FROZEN_HEAP_SIZE).
void* PalFreeRTOS_GetFrozenHeap(size_t* pSize);

// Milliseconds since the scheduler started, from the FreeRTOS tick count.
uint64_t PalFreeRTOS_GetTickCount64(void);
uint32_t PalFreeRTOS_GetTickRateHz(void);

void PalFreeRTOS_Sleep(uint32_t milliseconds);
void PalFreeRTOS_Yield(void);

// Opaque FreeRTOS task handle of the caller, or NULL before the scheduler starts.
void* PalFreeRTOS_GetCurrentTask(void);
void PalFreeRTOS_GetCurrentTaskStackBounds(void** ppStackLow, void** ppStackHigh);
// A stackSize of 0, or more than NATIVEAOT_TASK_STACK_SIZE, means NATIVEAOT_TASK_STACK_SIZE.
bool PalFreeRTOS_CreateTask(uint32_t (*pCallback)(void*), void* pContext, const char* pName, size_t stackSize);
// Thread.Priority, as System.Threading.ThreadPriority values (0 Lowest to 4 Highest).
bool PalFreeRTOS_SetTaskPriority(void* task, int32_t priority);
int32_t PalFreeRTOS_GetTaskPriority(void* task);

// Win32-style events on top of FreeRTOS event groups. Timeouts are in milliseconds and
// UINT32_MAX means wait forever. Wait returns true if the event was signaled.
void* PalFreeRTOS_CreateEvent(bool manualReset, bool initialState);
void PalFreeRTOS_DeleteEvent(void* pEvent);
void PalFreeRTOS_SetEvent(void* pEvent);
void PalFreeRTOS_ResetEvent(void* pEvent);
bool PalFreeRTOS_WaitEvent(void* pEvent, uint32_t timeoutMilliseconds);

// Recursive mutex.
void* PalFreeRTOS_CreateMutex(void);
void PalFreeRTOS_DeleteMutex(void* pMutex);
void PalFreeRTOS_AcquireMutex(void* pMutex);
void PalFreeRTOS_ReleaseMutex(void* pMutex);

void PalFreeRTOS_EnterCritical(void);
void PalFreeRTOS_ExitCritical(void);

// Sets up what the functions below need. The runtime calls it once, before any of them.
bool PalFreeRTOS_Initialize(void);

// How many cores the calling task can run on.
int32_t PalFreeRTOS_GetCoreCount(void);

// Like Win32's SuspendThread and ResumeThread. When PalFreeRTOS_SuspendTask returns, `task`
// (not the caller) is switched out with its registers saved, even if another core was running
// it, and it stays that way until PalFreeRTOS_ResumeTask. Task switching stops in between:
// interrupts still run, but the caller mustn't block.
void PalFreeRTOS_SuspendTask(void* task);
void PalFreeRTOS_ResumeTask(void* task);

// Like Win32's FlushProcessWriteBuffers: every other core that's running a task goes through a
// memory barrier.
void PalFreeRTOS_FlushProcessWriteBuffers(void);

// Where a task that isn't running saved its registers when it was switched out. Only good
// between PalFreeRTOS_SuspendTask and PalFreeRTOS_ResumeTask, so the task stays switched out.
typedef struct
{
    // The frame the core stacked: r0-r3, r12, lr, pc and xPSR, then s0-s15 and FPSCR if
    // pS16ToS31 isn't NULL.
    uint32_t* pExceptionFrame;
    uint32_t* pR4ToR11;
    // NULL if the task hasn't used the FPU.
    uint32_t* pS16ToS31;
} PalFreeRTOS_SavedRegisters;

void PalFreeRTOS_GetSavedRegisters(void* task, PalFreeRTOS_SavedRegisters* pRegisters);

//
// Provided by the runtime, for the app to call.
//

// For the app's HardFault/BusFault handler. `frame` is the exception frame the core stacked
// (r0-r3, r12, lr, pc, xpsr) and `faultAddress` the faulting data address (BFAR/MMFAR). If
// the fault is in managed code, or in a runtime helper it can unwind, rewrites the frame so
// the exception return raises the managed exception (NullReferenceException for addresses
// below 4 KB) and returns true. Otherwise leaves the frame alone and returns false.
//
// Reads near address 0 have to fault for this to see null dereferences, since ILC doesn't
// emit explicit null checks for small field offsets. How depends on the chip; see the Pico 2
// sample's rom_guard.c and fault_handler.c.
bool PalFreeRTOS_HandleFault(uint32_t* frame, uintptr_t faultAddress);

// For the app's HardFault/UsageFault handler, on an undefined instruction (UFSR.UNDEFINSTR).
// ILC emits double precision VFP instructions, which a single precision FPU (Cortex-M33,
// Cortex-M4F) doesn't have. If the faulting instruction is one of them and it came from a task,
// does it in software, writes the result into the task's registers, moves the frame's pc past it
// and returns true. Otherwise returns false. `excReturn` is the handler's EXC_RETURN (lr on
// entry). Results can land in s16-s31, which aren't in the frame, so the handler itself
// mustn't use s16-s31: restoring them on its way out would undo the result.
bool PalFreeRTOS_EmulateDoubleInstruction(uint32_t* frame, uint32_t excReturn);

#ifdef __cplusplus
}
#endif

#endif // __PAL_FREERTOS_H__
