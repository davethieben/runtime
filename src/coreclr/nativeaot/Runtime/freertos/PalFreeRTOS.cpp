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
#include "regdisplay.h"
#include "StackFrameIterator.h"
#include "thread.h"
#include "NativeContext.h"
#include "PalFreeRTOS.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The cores the runtime's tasks can run on: they take their cores from the task that starts
// the runtime (see PalFreeRTOS_CreateTask).
static int32_t s_coreCount;

bool PalInit()
{
    if (!PalFreeRTOS_Initialize())
    {
        return false;
    }

    s_coreCount = PalFreeRTOS_GetCoreCount();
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

// The glue requires configENABLE_MPU 0, so every page is already readable, writable and
// executable.
UInt32_BOOL PalVirtualProtect(_In_ void* pAddress, uintptr_t size, uint32_t protect)
{
    return UInt32_TRUE;
}

// For code the runtime writes into RAM (interop thunks). ARMv8-M cores like the M33 don't
// have an instruction cache of their own, so the new code only needs the writes finished
// and the pipeline refetched.
void PalFlushInstructionCache(_In_ void* pAddress, size_t size)
{
    __asm volatile("dsb\n"
                   "isb\n" ::: "memory");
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
    return s_coreCount;
}

// The runtime thread this task attached as, for RunManagedThread to detach when it ends.
static PLATFORM_THREAD_LOCAL void* t_attachedThread;

void PalAttachThread(void* thread)
{
    t_attachedThread = thread;
}

// The context of the interop thunk this thread called last (the delegate, for a function
// pointer from Marshal.GetFunctionPointerForDelegate). RhCommonStub sets it, and the delegate's
// reverse P/Invoke stub reads it. Same as Unix.
PLATFORM_THREAD_LOCAL intptr_t tls_thunkData;

EXTERN_C intptr_t* RhpGetThunkData()
{
    return &tls_thunkData;
}

FCIMPL0(intptr_t, RhGetCurrentThunkContext)
{
    return tls_thunkData;
}
FCIMPLEND

// FreeRTOS gives tasks their names when they're created.
bool PalSetCurrentThreadName(const char* name)
{
    return true;
}

// The OS thread id is the task handle (see PalGetCurrentOSThreadId).
bool PalSetThreadPriority(uint64_t osThreadId, int32_t priority)
{
    return PalFreeRTOS_SetTaskPriority((void*)(uintptr_t)osThreadId, priority);
}

int32_t PalGetThreadPriority(uint64_t osThreadId)
{
    return PalFreeRTOS_GetTaskPriority((void*)(uintptr_t)osThreadId);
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
// detach from the runtime when it ends. A stackSize of 0, or one bigger than the default,
// means the default (see PalFreeRTOS_CreateTask).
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

// Words of the exception frame a Cortex-M core stacks on exception entry. An extended frame
// (the task was using the FPU) adds s0-s15 and FPSCR after xPSR.
enum CortexMExceptionFrame
{
    FRAME_R0 = 0, FRAME_R1 = 1, FRAME_R2 = 2, FRAME_R3 = 3, FRAME_R12 = 4,
    FRAME_LR = 5, FRAME_PC = 6, FRAME_XPSR = 7, FRAME_S0 = 8, FRAME_FPSCR = 24,
    FRAME_WORDS = 8, EXTENDED_FRAME_WORDS = 26,
};

// xPSR for resuming at a function entry: Thumb state, no IT block in progress.
#define XPSR_THUMB_ONLY 0x01000000u
// Set when the core padded the stack by a word to keep the frame 8-byte aligned.
#define XPSR_STACK_PADDED (1u << 9)
// An IT block, or an LDM/STM the core will pick up partway through, in progress.
#define XPSR_IT_OR_ICI ((3u << 25) | (0x3Fu << 10))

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

//
// GC suspension
//
// PalHijack does what Windows does with SuspendThread and GetThreadContext.
// PalFreeRTOS_SuspendTask leaves the task switched out, with the registers the PendSV handler
// saved on its stack, and a task running on another core gets switched out first. At a GC safe
// point (which is anywhere in a loop that makes no calls), Thread::HijackCallback moves the
// task to RhpSuspendRedirected, which waits for the GC and then resumes the task through
// PalRestoreContext. Anywhere else in managed code it hijacks the return address.
//

void PalHijack(Thread* pThreadToHijack)
{
    // HijackCallback doesn't block, which PalFreeRTOS_SuspendTask needs. The one allocation it
    // can make, the thread's redirection context, needs a malloc that doesn't wait on a
    // FreeRTOS lock either (see the README).
    pthread_t thread = pThreadToHijack->GetOSThreadHandle();
    PalFreeRTOS_SuspendTask((void*)thread);

    NATIVE_CONTEXT context;
    if (PalGetCompleteThreadContext(thread, &context))
    {
        Thread::HijackCallback(&context, pThreadToHijack, false /* doInlineSuspend */);
    }

    PalFreeRTOS_ResumeTask((void*)thread);
}

HijackFunc* PalGetHijackTarget(_In_ HijackFunc* defaultHijackTarget)
{
    return defaultHijackTarget;
}

// Thread::Redirect keeps one of these per thread, and ~Thread frees it with delete[].
NATIVE_CONTEXT* PalAllocateCompleteOSContext(_Out_ uint8_t** contextBuffer)
{
    uint8_t* buffer = new (nothrow) uint8_t[sizeof(NATIVE_CONTEXT)];
    *contextBuffer = buffer;
    return (NATIVE_CONTEXT*)buffer;
}

// hThread is a task PalHijack suspended with PalFreeRTOS_SuspendTask.
bool PalGetCompleteThreadContext(pthread_t hThread, _Out_ NATIVE_CONTEXT* pCtx)
{
    PalFreeRTOS_SavedRegisters saved;
    PalFreeRTOS_GetSavedRegisters((void*)hThread, &saved);
    const uint32_t* frame = saved.pExceptionFrame;
    CONTEXT* ctx = &pCtx->ctx;

    ctx->ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    ctx->R0 = frame[FRAME_R0];
    ctx->R1 = frame[FRAME_R1];
    ctx->R2 = frame[FRAME_R2];
    ctx->R3 = frame[FRAME_R3];
    ctx->R4 = saved.pR4ToR11[0];
    ctx->R5 = saved.pR4ToR11[1];
    ctx->R6 = saved.pR4ToR11[2];
    ctx->R7 = saved.pR4ToR11[3];
    ctx->R8 = saved.pR4ToR11[4];
    ctx->R9 = saved.pR4ToR11[5];
    ctx->R10 = saved.pR4ToR11[6];
    ctx->R11 = saved.pR4ToR11[7];
    ctx->R12 = frame[FRAME_R12];
    ctx->Lr = frame[FRAME_LR];
    ctx->Pc = frame[FRAME_PC];
    ctx->Cpsr = frame[FRAME_XPSR];

    size_t frameWords = FRAME_WORDS;
    if (saved.pS16ToS31 != NULL)
    {
        ctx->ContextFlags |= CONTEXT_FLOATING_POINT;
        memcpy(&ctx->S[0], frame + FRAME_S0, 16 * sizeof(uint32_t));
        memcpy(&ctx->S[16], saved.pS16ToS31, 16 * sizeof(uint32_t));
        ctx->Fpscr = frame[FRAME_FPSCR];
        frameWords = EXTENDED_FRAME_WORDS;
    }

    // The task's SP is just past the frame, and past the padding word if there is one.
    uintptr_t sp = (uintptr_t)(frame + frameWords);
    if ((frame[FRAME_XPSR] & XPSR_STACK_PADDED) != 0)
    {
        sp += sizeof(uint32_t);
    }

    ctx->Sp = (uint32_t)sp;
    return true;
}

// Thread::Redirect only moves the pc, so that's all this writes back.
bool PalSetThreadContext(pthread_t hThread, _Out_ NATIVE_CONTEXT* pCtx)
{
    PalFreeRTOS_SavedRegisters saved;
    PalFreeRTOS_GetSavedRegisters((void*)hThread, &saved);
    uint32_t* frame = saved.pExceptionFrame;

    // Resuming somewhere else would drop an IT block, or an LDM/STM the core picks up where
    // it left off. Failing here makes HijackCallback hijack the return address instead.
    if ((frame[FRAME_XPSR] & XPSR_IT_OR_ICI) != 0)
    {
        return false;
    }

    frame[FRAME_PC] = pCtx->ctx.Pc & ~1u;
    return true;
}

static_assert(offsetof(NATIVE_CONTEXT, ctx) == 0, "PalRestoreContext takes the CONTEXT's address");
static_assert(offsetof(CONTEXT, R12) == offsetof(CONTEXT, R1) + 11 * sizeof(uint32_t), "PalRestoreContext loads r1-r12 with one ldm");

// Resumes a task where the context says, with all of its registers. RhpSuspendRedirected calls
// this on the task's own stack, below the SP it's going back to.
__attribute__((naked)) void PalRestoreContext(NATIVE_CONTEXT* pCtx)
{
    __asm volatile(
        // FPU registers, if the task was using the FPU.
        "ldr r1, [r0, %[contextFlags]]\n"
        "tst r1, %[floatingPointBit]\n"
        "beq 1f\n"
        "add r1, r0, %[s0]\n"
        "vldmia r1, {s0-s31}\n"
        "ldr r1, [r0, %[fpscr]]\n"
        "vmsr fpscr, r1\n"
        "1:\n"
        // Move SP to 8 bytes below the task's SP and put its r0 and pc there, so one pop
        // loads both at the end. Nothing below the task's SP is live, and the CONTEXT is on
        // the heap.
        "ldr r1, [r0, %[sp]]\n"
        "sub r1, r1, #8\n"
        "mov sp, r1\n"
        "ldr r1, [r0, %[r0]]\n"
        "ldr r2, [r0, %[pc]]\n"
        "orr r2, r2, #1\n"      // Thumb state
        "strd r1, r2, [sp]\n"
        "ldr lr, [r0, %[lr]]\n"
        "ldr r2, [r0, %[cpsr]]\n"
        "add r0, r0, %[r1]\n"
        // Nothing after this changes the flags.
        "msr APSR_nzcvq, r2\n"
        "ldmia r0, {r1-r12}\n"
        "pop {r0, pc}\n"
        :
        : [contextFlags] "i" (offsetof(CONTEXT, ContextFlags)),
          [floatingPointBit] "i" (CONTEXT_FLOATING_POINT & ~CONTEXT_ARM),
          [s0] "i" (offsetof(CONTEXT, S)),
          [fpscr] "i" (offsetof(CONTEXT, Fpscr)),
          [sp] "i" (offsetof(CONTEXT, Sp)),
          [r0] "i" (offsetof(CONTEXT, R0)),
          [pc] "i" (offsetof(CONTEXT, Pc)),
          [lr] "i" (offsetof(CONTEXT, Lr)),
          [cpsr] "i" (offsetof(CONTEXT, Cpsr)),
          [r1] "i" (offsetof(CONTEXT, R1)));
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
    PalFreeRTOS_FlushProcessWriteBuffers();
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
