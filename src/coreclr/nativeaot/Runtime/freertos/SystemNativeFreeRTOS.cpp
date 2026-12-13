// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

//
// The System.Native imports that ILC's linux-arm CoreLib needs, implemented for FreeRTOS.
//
// This covers only what a minimal app pulls in. Add more as apps need them; anything missing
// shows up as an undefined SystemNative_* symbol at link time.
//

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "PalFreeRTOS.h"

#define PALEXPORT extern "C"

PALEXPORT __attribute__((noreturn)) void SystemNative_Abort(void)
{
    abort();
}

PALEXPORT void* SystemNative_Malloc(uintptr_t size)
{
    return malloc(size);
}

PALEXPORT void SystemNative_Free(void* ptr)
{
    free(ptr);
}

PALEXPORT int32_t SystemNative_GetErrNo(void)
{
    return errno;
}

PALEXPORT void SystemNative_SetErrNo(int32_t errorCode)
{
    errno = errorCode;
}

// There's no environment on FreeRTOS.
PALEXPORT char* SystemNative_GetEnv(const char* variable)
{
    return nullptr;
}

PALEXPORT void SystemNative_LogError(uint8_t* buffer, int32_t length)
{
    fwrite(buffer, 1, (size_t)length, stderr);
    fflush(stderr);
}

// CoreLib on Unix hard-codes Stopwatch.Frequency to 1 GHz, so this returns nanoseconds.
PALEXPORT int64_t SystemNative_GetTimestamp(void)
{
    return (int64_t)PalFreeRTOS_GetTickCount64() * 1000000;
}

// Milliseconds, for Environment.TickCount64.
PALEXPORT int64_t SystemNative_GetLowResolutionTimestamp(void)
{
    return (int64_t)PalFreeRTOS_GetTickCount64();
}

// Returning -1 tells CoreLib the current CPU isn't available.
PALEXPORT int32_t SystemNative_SchedGetCpu(void)
{
    return -1;
}

// Not for anything security related; CoreLib uses it to seed hashing and Random.
PALEXPORT void SystemNative_GetNonCryptographicallySecureRandomBytes(uint8_t* buffer, int32_t bufferLength)
{
    static uint32_t s_state;
    if (s_state == 0)
    {
        s_state = (uint32_t)PalFreeRTOS_GetTickCount64() ^ (uint32_t)(uintptr_t)&s_state ^ 0x9E3779B9u;
    }

    for (int32_t i = 0; i < bufferLength; i++)
    {
        // xorshift32
        s_state ^= s_state << 13;
        s_state ^= s_state >> 17;
        s_state ^= s_state << 5;
        buffer[i] = (uint8_t)s_state;
    }
}

//
// Memory mapping. Only anonymous mappings make sense without an MMU.
//

// Matches PAL_MAP_ANONYMOUS in System.Native's pal_io.h.
#define PAL_MAP_ANONYMOUS 0x10

PALEXPORT void* SystemNative_MMap(void* address, uint64_t length, int32_t protection, int32_t flags, intptr_t fd, int64_t offset)
{
    if ((flags & PAL_MAP_ANONYMOUS) == 0 || length > SIZE_MAX)
    {
        errno = ENOTSUP;
        return (void*)-1;
    }

    // mmap'd anonymous memory reads as zero.
    void* memory = calloc(1, (size_t)length);
    if (memory == nullptr)
    {
        errno = ENOMEM;
        return (void*)-1;
    }

    return memory;
}

PALEXPORT int32_t SystemNative_MUnmap(void* address, uint64_t length)
{
    free(address);
    return 0;
}

// No MMU, so there's nothing to protect.
PALEXPORT int32_t SystemNative_MProtect(void* address, uint64_t length, int32_t protection)
{
    return 0;
}

//
// LowLevelMonitor: a mutex plus a condition variable, built from a FreeRTOS mutex and an
// auto-reset event. Like a pthread condition variable, waits can wake spuriously.
//

struct LowLevelMonitor
{
    void* mutex;
    void* signal;
};

PALEXPORT LowLevelMonitor* SystemNative_LowLevelMonitor_Create(void)
{
    LowLevelMonitor* monitor = (LowLevelMonitor*)malloc(sizeof(LowLevelMonitor));
    if (monitor == nullptr)
    {
        return nullptr;
    }

    monitor->mutex = PalFreeRTOS_CreateMutex();
    monitor->signal = PalFreeRTOS_CreateEvent(false, false);
    if (monitor->mutex == nullptr || monitor->signal == nullptr)
    {
        abort();
    }

    return monitor;
}

PALEXPORT void SystemNative_LowLevelMonitor_Destroy(LowLevelMonitor* monitor)
{
    PalFreeRTOS_DeleteEvent(monitor->signal);
    PalFreeRTOS_DeleteMutex(monitor->mutex);
    free(monitor);
}

PALEXPORT void SystemNative_LowLevelMonitor_Acquire(LowLevelMonitor* monitor)
{
    PalFreeRTOS_AcquireMutex(monitor->mutex);
}

PALEXPORT void SystemNative_LowLevelMonitor_Release(LowLevelMonitor* monitor)
{
    PalFreeRTOS_ReleaseMutex(monitor->mutex);
}

PALEXPORT int32_t SystemNative_LowLevelMonitor_TimedWait(LowLevelMonitor* monitor, int32_t timeoutMilliseconds)
{
    PalFreeRTOS_ReleaseMutex(monitor->mutex);
    bool signaled = PalFreeRTOS_WaitEvent(monitor->signal, timeoutMilliseconds < 0 ? UINT32_MAX : (uint32_t)timeoutMilliseconds);
    PalFreeRTOS_AcquireMutex(monitor->mutex);
    return signaled ? 1 : 0;
}

PALEXPORT void SystemNative_LowLevelMonitor_Wait(LowLevelMonitor* monitor)
{
    SystemNative_LowLevelMonitor_TimedWait(monitor, -1);
}

PALEXPORT void SystemNative_LowLevelMonitor_Signal_Release(LowLevelMonitor* monitor)
{
    PalFreeRTOS_SetEvent(monitor->signal);
    PalFreeRTOS_ReleaseMutex(monitor->mutex);
}
