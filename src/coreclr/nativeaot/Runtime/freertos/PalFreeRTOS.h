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

// Milliseconds since the scheduler started, from the FreeRTOS tick count.
uint64_t PalFreeRTOS_GetTickCount64(void);
uint32_t PalFreeRTOS_GetTickRateHz(void);

void PalFreeRTOS_Sleep(uint32_t milliseconds);
void PalFreeRTOS_Yield(void);

// Opaque FreeRTOS task handle of the caller, or NULL before the scheduler starts.
void* PalFreeRTOS_GetCurrentTask(void);
void PalFreeRTOS_GetCurrentTaskStackBounds(void** ppStackLow, void** ppStackHigh);
bool PalFreeRTOS_CreateTask(uint32_t (*pCallback)(void*), void* pContext, const char* pName);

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

#ifdef __cplusplus
}
#endif

#endif // __PAL_FREERTOS_H__
