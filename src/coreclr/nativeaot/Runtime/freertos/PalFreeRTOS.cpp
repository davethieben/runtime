// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

//
// Runtime PAL for FreeRTOS. OS calls go through the glue in PalFreeRTOS.h, which the app
// compiles against its own FreeRTOSConfig.h.
//

#include "common.h"
#include "gcenv.h"
#include "gcenv.ee.h"
#include "gcconfig.h"
#include "pal.h"
#include "holder.h"
#include "PalFreeRTOS.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool PalInit()
{
    GCConfig::Initialize();

    if (!GCToOSInterface::Initialize())
    {
        return false;
    }

    return true;
}

void RhFailFast()
{
    abort();
}

void PalPrintFatalError(const char* message)
{
    fputs(message, stderr);
    fflush(stderr);
}

//
// Module info. A FreeRTOS app is one statically linked image, so there's exactly one module.
//

// ld defines this for the section ILC puts managed code in; the bootstrapper uses it too.
extern "C" char __start___managedcode[];

// The handle is the start of the managed code. CoreLib prints stack trace frames as offsets
// from it, and offsets into the __managedcode section go straight to
// `addr2line -j __managedcode`. Everything else only uses it as an ID.
HANDLE PalGetModuleHandleFromPointer(_In_ void* pointer)
{
    return (HANDLE)__start___managedcode;
}

int32_t PalGetModuleFileName(_Out_ const TCHAR** pModuleNameOut, HANDLE moduleBase)
{
    static const TCHAR s_moduleName[] = "app";
    *pModuleNameOut = s_moduleName;
    return (int32_t)strlen(s_moduleName);
}

// Only used to recognize hardware faults inside the runtime itself, which needs the Phase 6
// fault handlers anyway. Report an empty range until then.
void PalGetModuleBounds(HANDLE hOsHandle, _Out_ uint8_t ** ppLowerBound, _Out_ uint8_t ** ppUpperBound)
{
    *ppLowerBound = NULL;
    *ppUpperBound = NULL;
}

//
// Memory. There's no virtual memory, so these come straight from the heap.
//

void* PalVirtualAlloc(uintptr_t size, uint32_t protect)
{
    // Callers count on VirtualAlloc semantics: page-aligned (AllocHeap asserts it) and zeroed.
    size = ALIGN_UP(size, OS_PAGE_SIZE);
    void* memory = aligned_alloc(OS_PAGE_SIZE, size);
    if (memory != NULL)
    {
        memset(memory, 0, size);
    }

    return memory;
}

void PalVirtualFree(_In_ void* pAddress, uintptr_t size)
{
    free(pAddress);
}

//
// Threads
//

uint64_t PalGetCurrentOSThreadId()
{
    // Before the scheduler starts, everything runs on the one boot thread.
    void* task = PalFreeRTOS_GetCurrentTask();
    return task != NULL ? (uint64_t)(uintptr_t)task : 1;
}

uint32_t GetCurrentThreadId()
{
    return (uint32_t)PalGetCurrentOSThreadId();
}

bool PalGetMaximumStackBounds(_Out_ void** ppStackLowOut, _Out_ void** ppStackHighOut)
{
    PalFreeRTOS_GetCurrentTaskStackBounds(ppStackLowOut, ppStackHighOut);
    return *ppStackLowOut != NULL;
}

int32_t PalGetProcessCpuCount()
{
    // The runtime only runs on one core for now (configNUMBER_OF_CORES 1).
    return 1;
}

// The runtime thread this task attached as, for RunManagedThread to detach when it ends.
static PLATFORM_THREAD_LOCAL void* t_attachedThread;

void PalAttachThread(void* thread)
{
    t_attachedThread = thread;
}

// FreeRTOS gives tasks their names when they're created.
bool PalSetCurrentThreadName(const char* name)
{
    return true;
}

void PalSleep(uint32_t milliseconds)
{
    PalFreeRTOS_Sleep(milliseconds);
}

UInt32_BOOL PalSwitchToThread()
{
    PalFreeRTOS_Yield();
    return UInt32_TRUE;
}

bool PalStartBackgroundGCThread(_In_ BackgroundCallback callback, _In_opt_ void* pCallbackContext)
{
    return PalFreeRTOS_CreateTask(callback, pCallbackContext, ".NET BGC", 0);
}

bool PalStartFinalizerThread(_In_ BackgroundCallback callback, _In_opt_ void* pCallbackContext)
{
    return PalFreeRTOS_CreateTask(callback, pCallbackContext, ".NET Finalizer", 0);
}

struct ManagedThreadStart
{
    void* (*startAddress)(void*);
    void* parameter;
};

// FreeRTOS has nothing like the pthread key destructor Unix uses to detach a thread that
// exits, so the task detaches once the managed thread returns. That runs the managed exit
// callback, which is what lets Thread.Join return.
static uint32_t RunManagedThread(void* pContext)
{
    ManagedThreadStart start = *(ManagedThreadStart*)pContext;
    free(pContext);

    start.startAddress(start.parameter);

    if (t_attachedThread != nullptr)
    {
        RuntimeThreadShutdown(t_attachedThread);
    }

    return 0;
}

// Thread.Start. It's a System.Native import, but it lives here because the task has to
// detach from the runtime when it ends. A stackSize of 0 means the default.
extern "C" int32_t SystemNative_CreateThread(uintptr_t stackSize, void* (*startAddress)(void*), void* parameter)
{
    ManagedThreadStart* pStart = (ManagedThreadStart*)malloc(sizeof(ManagedThreadStart));
    if (pStart == nullptr)
    {
        return 0;
    }

    pStart->startAddress = startAddress;
    pStart->parameter = parameter;

    if (!PalFreeRTOS_CreateTask(RunManagedThread, pStart, ".NET Thread", stackSize))
    {
        free(pStart);
        return 0;
    }

    return 1;
}

//
// Hardware faults
//

int32_t RhpHardwareExceptionHandler(uintptr_t faultCode, uintptr_t faultAddress,
    PAL_LIMITED_CONTEXT* palContext, uintptr_t* arg0Reg, uintptr_t* arg1Reg);

class RuntimeInstance;
RuntimeInstance* GetRuntimeInstance();

// Words of the exception frame a Cortex-M core stacks on fault entry.
enum CortexMExceptionFrame { FRAME_R0 = 0, FRAME_R1 = 1, FRAME_LR = 5, FRAME_PC = 6, FRAME_XPSR = 7 };

// xPSR for resuming at a function entry: Thumb state, no IT block in progress.
#define XPSR_THUMB_ONLY 0x01000000u

extern "C" bool PalFreeRTOS_HandleFault(uint32_t* frame, uintptr_t faultAddress)
{
    // Faults can come before the runtime is up (or from native code during boot), and a
    // fault inside the fault handler locks up the core.
    if (GetRuntimeInstance() == NULL)
    {
        return false;
    }

    // RhpHardwareExceptionHandler only reads the IP and LR of the fault site on ARM. The
    // callee-saved registers are still live, and RhpThrowHwEx picks them up itself.
    PAL_LIMITED_CONTEXT context = {};
    context.IP = frame[FRAME_PC];
    context.LR = frame[FRAME_LR];

    uintptr_t arg0;
    uintptr_t arg1;
    if (RhpHardwareExceptionHandler(STATUS_ACCESS_VIOLATION, faultAddress, &context, &arg0, &arg1) != EXCEPTION_CONTINUE_EXECUTION)
    {
        return false;
    }

    // Same as a signal handler redirecting its context: the exception return lands in
    // RhpThrowHwEx with the fault code and faulting IP as its arguments.
    frame[FRAME_R0] = (uint32_t)arg0;
    frame[FRAME_R1] = (uint32_t)arg1;
    frame[FRAME_PC] = (uint32_t)context.GetIp() & ~1u;
    frame[FRAME_XPSR] = XPSR_THUMB_ONLY;
    return true;
}

// No return address hijacking yet: GC suspension relies on threads reaching a GC poll.
void PalHijack(Thread* pThreadToHijack)
{
}

HijackFunc* PalGetHijackTarget(_In_ HijackFunc* defaultHijackTarget)
{
    return defaultHijackTarget;
}

//
// Events
//

HANDLE PalCreateEventW(_In_opt_ LPSECURITY_ATTRIBUTES pEventAttributes, UInt32_BOOL manualReset, UInt32_BOOL initialState, _In_opt_z_ LPCWSTR pName)
{
    return (HANDLE)PalFreeRTOS_CreateEvent(manualReset != UInt32_FALSE, initialState != UInt32_FALSE);
}

UInt32_BOOL PalCloseHandle(HANDLE handle)
{
    // Events are the only handles the FreeRTOS PAL hands out.
    if (handle != NULL)
    {
        PalFreeRTOS_DeleteEvent(handle);
    }

    return UInt32_TRUE;
}

UInt32_BOOL PalSetEvent(HANDLE handle)
{
    PalFreeRTOS_SetEvent(handle);
    return UInt32_TRUE;
}

UInt32_BOOL PalResetEvent(HANDLE handle)
{
    PalFreeRTOS_ResetEvent(handle);
    return UInt32_TRUE;
}

uint32_t PalWaitForSingleObjectEx(HANDLE handle, uint32_t timeout, UInt32_BOOL alertable)
{
    return PalFreeRTOS_WaitEvent(handle, timeout) ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
}

uint32_t PalCompatibleWaitAny(UInt32_BOOL alertable, uint32_t timeout, uint32_t handleCount, HANDLE* pHandles, UInt32_BOOL allowReentrantWait)
{
    // The runtime only ever waits on one handle here.
    ASSERT(handleCount == 1);
    return PalWaitForSingleObjectEx(pHandles[0], timeout, alertable);
}

HANDLE PalCreateLowMemoryResourceNotification()
{
    return NULL;
}

//
// Misc
//

void PalFlushProcessWriteBuffers()
{
    __sync_synchronize();
}

uint32_t PalGetCurrentProcessId()
{
    return 1;
}

// There's no environment on FreeRTOS.
uint32_t PalGetEnvironmentVariable(_In_opt_ LPCSTR lpName, _Out_writes_to_opt_(nSize, return + 1) LPSTR lpBuffer, _In_ uint32_t nSize)
{
    return 0;
}

char* PalCopyTCharAsChar(const TCHAR* toCopy)
{
    NewArrayHolder<char> copy {new (nothrow) char[strlen(toCopy) + 1]};
    if (copy.IsNull())
    {
        return nullptr;
    }

    strcpy(copy, toCopy);
    return copy.Extract();
}

// FreeRTOS has no wall clock. Report the Windows epoch plus uptime until there's an RTC hook.
void PalGetSystemTimeAsFileTime(FILETIME* lpSystemTimeAsFileTime)
{
    uint64_t fileTime = PalFreeRTOS_GetTickCount64() * 10000;
    lpSystemTimeAsFileTime->dwLowDateTime = (uint32_t)fileTime;
    lpSystemTimeAsFileTime->dwHighDateTime = (uint32_t)(fileTime >> 32);
}
