// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

//
// The System.Native imports that ILC's linux-arm CoreLib needs, implemented for FreeRTOS.
//
// This covers only what apps have pulled in so far. Add more as apps need them; anything
// missing shows up as an undefined SystemNative_* symbol at link time. The errno functions
// (GetErrNo, SetErrNo, ConvertErrorPlatformToPal/PalToPlatform, StrErrorR) and the SNPrintF
// wrappers come from System.Native's own pal_errno.c and pal_string.c (see
// Runtime/CMakeLists.txt).
//

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

PALEXPORT void* SystemNative_Calloc(uintptr_t num, uintptr_t size)
{
    return calloc(num, size);
}

PALEXPORT void SystemNative_Free(void* ptr)
{
    free(ptr);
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

// 100 ns ticks since the Unix epoch, for DateTime.UtcNow. FreeRTOS has no wall clock, so it's
// uptime: DateTime.UtcNow starts at 1970-01-01 when the scheduler starts.
PALEXPORT int64_t SystemNative_GetSystemTimeAsTicks(void)
{
    return (int64_t)PalFreeRTOS_GetTickCount64() * 10000;
}

// The process's CPU use since the last call, in percent, for the thread pool. FreeRTOS keeps no
// per-process CPU time, so this reports none, and the pool never holds back new threads
// because the CPU looks busy.
PALEXPORT double SystemNative_GetCpuUtilization(void* previousCpuInfo)
{
    return 0;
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

// Match PAL_PROT_NONE and PAL_MAP_ANONYMOUS in System.Native's pal_io.h.
#define PAL_PROT_NONE 0
#define PAL_MAP_ANONYMOUS 0x10

static bool s_frozenHeapMapped;

// A reservation (PROT_NONE) can't be backed later without an MMU. The only one comes from
// CoreLib's frozen object heap, which reserves 4 MB, commits it 64 KB at a time with MProtect,
// and only uses what it has allocated. So it gets the frozen heap the app set aside, and
// RhUpdateFrozenSegment (GCHelpers.cpp) fails fast if it outgrows that.
static void* MapFrozenHeap()
{
    size_t size;
    void* heap = PalFreeRTOS_GetFrozenHeap(&size);
    if (s_frozenHeapMapped)
    {
        errno = ENOMEM;
        return nullptr;
    }

    s_frozenHeapMapped = true;
    memset(heap, 0, size);
    return heap;
}

// Returns null on failure, like System.Native's version; CoreLib checks for that, not MAP_FAILED.
PALEXPORT void* SystemNative_MMap(void* address, uint64_t length, int32_t protection, int32_t flags, intptr_t fd, int64_t offset)
{
    if ((flags & PAL_MAP_ANONYMOUS) == 0 || length > SIZE_MAX)
    {
        errno = ENOTSUP;
        return nullptr;
    }

    if (protection == PAL_PROT_NONE)
    {
        return MapFrozenHeap();
    }

    // mmap'd anonymous memory reads as zero.
    void* memory = calloc(1, (size_t)length);
    if (memory == nullptr)
    {
        errno = ENOMEM;
        return nullptr;
    }

    return memory;
}

PALEXPORT int32_t SystemNative_MUnmap(void* address, uint64_t length)
{
    size_t size;
    if (address == PalFreeRTOS_GetFrozenHeap(&size))
    {
        s_frozenHeapMapped = false;
    }
    else
    {
        free(address);
    }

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

//
// Files and the console. There's no file system and no other file descriptors: only stdin,
// stdout and stderr exist, and they go to whatever newlib's read/write are wired to (the Pico
// SDK sends them to its stdio, USB serial and UART). Console only needs Dup, Write and Close
// on those; the rest (mostly for loading a terminfo database) fail the way they would for a
// missing file.
//

static bool IsStandardStream(intptr_t fd)
{
    return fd == STDIN_FILENO || fd == STDOUT_FILENO || fd == STDERR_FILENO;
}

static int32_t FailWith(int error)
{
    errno = error;
    return -1;
}

PALEXPORT intptr_t SystemNative_Dup(intptr_t oldfd)
{
    // The standard streams can't be duplicated, so hand back the same one; Close leaves the
    // standard streams open.
    return IsStandardStream(oldfd) ? oldfd : FailWith(EBADF);
}

PALEXPORT int32_t SystemNative_Close(intptr_t fd)
{
    return IsStandardStream(fd) ? 0 : FailWith(EBADF);
}

PALEXPORT int32_t SystemNative_Write(intptr_t fd, const void* buffer, int32_t bufferSize)
{
    if (fd != STDOUT_FILENO && fd != STDERR_FILENO)
    {
        return FailWith(EBADF);
    }

    return (int32_t)write((int)fd, buffer, (size_t)bufferSize);
}

PALEXPORT int32_t SystemNative_Read(intptr_t fd, void* buffer, int32_t bufferSize)
{
    if (fd != STDIN_FILENO)
    {
        return FailWith(EBADF);
    }

    return (int32_t)read((int)fd, buffer, (size_t)bufferSize);
}

PALEXPORT int32_t SystemNative_PRead(intptr_t fd, void* buffer, int32_t bufferSize, int64_t fileOffset)
{
    return FailWith(IsStandardStream(fd) ? ESPIPE : EBADF);
}

PALEXPORT int64_t SystemNative_LSeek(intptr_t fd, int64_t offset, int32_t whence)
{
    return FailWith(IsStandardStream(fd) ? ESPIPE : EBADF);
}

PALEXPORT int32_t SystemNative_FLock(intptr_t fd, int32_t operation)
{
    return FailWith(EBADF);
}

PALEXPORT int32_t SystemNative_FStat(intptr_t fd, void* output)
{
    return FailWith(EBADF);
}

PALEXPORT intptr_t SystemNative_Open(const char* path, int32_t flags, int32_t mode)
{
    return FailWith(ENOENT);
}

PALEXPORT int32_t SystemNative_Stat(const char* path, void* output)
{
    return FailWith(ENOENT);
}

PALEXPORT int32_t SystemNative_Unlink(const char* path)
{
    return FailWith(ENOENT);
}

PALEXPORT char* SystemNative_GetCwd(char* buffer, int32_t bufferSize)
{
    if (bufferSize < 2)
    {
        errno = ERANGE;
        return nullptr;
    }

    strcpy(buffer, "/");
    return buffer;
}

extern "C" int32_t SystemNative_ConvertErrorPlatformToPal(int32_t platformErrno);

// Returns a PAL error code rather than setting errno. Console only polls after a write that
// would block, which never happens here.
PALEXPORT int32_t SystemNative_Poll(void* pollEvents, uint32_t eventCount, int32_t milliseconds, uint32_t* triggered)
{
    *triggered = 0;
    return SystemNative_ConvertErrorPlatformToPal(ENOTSUP);
}

//
// Users. There's one, and no user database.
//

PALEXPORT uint32_t SystemNative_GetEUid(void)
{
    return 0;
}

// -1 means no entry for the user, the same as getpwuid_r finding nothing.
PALEXPORT int32_t SystemNative_GetPwUidR(uint32_t uid, void* pwd, char* buf, int32_t buflen)
{
    return -1;
}

//
// Terminal. The serial port isn't treated as a terminal: IsATty says no, so Console treats
// input and output as redirected and doesn't send terminal control sequences.
//

PALEXPORT int32_t SystemNative_IsATty(intptr_t fd)
{
    return 0;
}

PALEXPORT int32_t SystemNative_InitializeTerminalAndSignalHandling(void)
{
    return 1;
}

PALEXPORT void SystemNative_UninitializeTerminal(void)
{
}

PALEXPORT void SystemNative_SetKeypadXmit(intptr_t fd, const char* terminfoString)
{
}

PALEXPORT void SystemNative_SetTerminalInvalidationHandler(void (*callback)(void))
{
}

// Console's terminal-mode input (raw reads with echo off). It reads through Read instead,
// since stdin isn't a terminal, but the calls are still referenced.
PALEXPORT void SystemNative_InitializeConsoleBeforeRead(uint8_t minChars, uint8_t decisecondsTimeout)
{
}

PALEXPORT void SystemNative_UninitializeConsoleAfterRead(void)
{
}

PALEXPORT int32_t SystemNative_ReadStdin(void* buffer, int32_t bufferSize)
{
    return SystemNative_Read(STDIN_FILENO, buffer, bufferSize);
}

PALEXPORT int32_t SystemNative_GetWindowSize(intptr_t fd, void* windowSize)
{
    return FailWith(ENOTTY);
}

PALEXPORT void SystemNative_GetControlCharacters(
    int32_t* controlCharacterNames, uint8_t* controlCharacterValues, int32_t controlCharacterLength, uint8_t* posixDisableValue)
{
    // No terminal, so every control character is disabled.
    *posixDisableValue = 0;
    memset(controlCharacterValues, 0, (size_t)controlCharacterLength);
}
