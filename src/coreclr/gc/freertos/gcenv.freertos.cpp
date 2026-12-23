// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

//
// GC OS interface for FreeRTOS.
//
// There's no virtual memory, so "reserving" hands out pieces of the fixed GC heap the app set
// aside (NATIVEAOT_GC_HEAP_SIZE, see nativeaot/Runtime/freertos/PalFreeRTOSGlue.c), and
// committing just zeroes memory that's already there. The GC sizes its segments from that
// heap (see get_valid_segment_size in gc.cpp), so everything it reserves, including the card
// and brick tables, has to fit inside it.
//

#include <cstdint>
#include <cstddef>
#include <cstring>

#include "common.h"
#include "gcenv.h"
#include "gcenv.unix.inl"

#include "PalFreeRTOS.h"

// The GC assumes at least 4 KB pages when it rounds commits and sizes its tables.
uint32_t g_pageSizeUnixInl = 0x1000;

static uint8_t* g_gcHeapStart;
static size_t g_gcHeapSize;
static size_t g_gcHeapReserved;

static bool IsInGCHeap(void* address, size_t size)
{
    uint8_t* start = (uint8_t*)address;
    return start >= g_gcHeapStart && size <= g_gcHeapSize && (size_t)(start - g_gcHeapStart) <= g_gcHeapSize - size;
}

bool GCToOSInterface::Initialize()
{
    g_gcHeapStart = (uint8_t*)PalFreeRTOS_GetGCHeap(&g_gcHeapSize);
    g_gcHeapReserved = 0;
    return g_gcHeapStart != nullptr && g_gcHeapSize != 0;
}

void GCToOSInterface::Shutdown()
{
}

//
// Memory
//

void* GCToOSInterface::VirtualReserve(size_t size, size_t alignment, uint32_t flags, uint16_t node)
{
    if (alignment < OS_PAGE_SIZE)
    {
        alignment = OS_PAGE_SIZE;
    }

    uintptr_t next = (uintptr_t)g_gcHeapStart + g_gcHeapReserved;
    uintptr_t aligned = (next + alignment - 1) & ~(uintptr_t)(alignment - 1);
    size_t offset = aligned - (uintptr_t)g_gcHeapStart;

    if (offset > g_gcHeapSize || size > g_gcHeapSize - offset)
    {
        return nullptr;
    }

    g_gcHeapReserved = offset + size;
    return (void*)aligned;
}

bool GCToOSInterface::VirtualRelease(void* address, size_t size)
{
    // Only the most recent reservation can be handed back; anything else stays used. The GC
    // reserves once at startup and only releases on failure paths, so this is enough.
    if ((uint8_t*)address + size == g_gcHeapStart + g_gcHeapReserved)
    {
        g_gcHeapReserved = (uint8_t*)address - g_gcHeapStart;
    }

    return true;
}

void* GCToOSInterface::VirtualReserveAndCommitLargePages(size_t size, uint16_t node)
{
    return nullptr;
}

bool GCToOSInterface::VirtualCommit(void* address, size_t size, uint16_t node)
{
    if (!IsInGCHeap(address, size))
    {
        return false;
    }

    // Freshly committed memory has to read as zero, same as new pages from a real OS.
    memset(address, 0, size);
    return true;
}

bool GCToOSInterface::VirtualDecommit(void* address, size_t size)
{
    return IsInGCHeap(address, size);
}

bool GCToOSInterface::VirtualReset(void* address, size_t size, bool unlock)
{
    return IsInGCHeap(address, size);
}

bool GCToOSInterface::SupportsWriteWatch()
{
    return false;
}

void GCToOSInterface::ResetWriteWatch(void* address, size_t size)
{
}

bool GCToOSInterface::GetWriteWatch(bool resetState, void* address, size_t size, void** pageAddresses, uintptr_t* pageAddressesCount)
{
    return false;
}

size_t GCToOSInterface::GetVirtualMemoryLimit()
{
    return g_gcHeapSize;
}

size_t GCToOSInterface::GetVirtualMemoryMaxAddress()
{
    return (size_t)-1;
}

// Report the GC heap as all the physical memory there is. The GC's segment sizes and memory
// load are based on it.
uint64_t GCToOSInterface::GetPhysicalMemoryLimit(bool* is_restricted)
{
    if (is_restricted != nullptr)
    {
        *is_restricted = false;
    }

    return g_gcHeapSize;
}

void GCToOSInterface::GetMemoryStatus(uint64_t restricted_limit, uint32_t* memory_load, uint64_t* available_physical, uint64_t* available_page_file)
{
    if (memory_load != nullptr)
    {
        *memory_load = (uint32_t)((uint64_t)g_gcHeapReserved * 100 / g_gcHeapSize);
    }

    if (available_physical != nullptr)
    {
        *available_physical = g_gcHeapSize - g_gcHeapReserved;
    }

    if (available_page_file != nullptr)
    {
        *available_page_file = 0;
    }
}

size_t GCToOSInterface::GetCacheSizePerLogicalCpu(bool trueSize)
{
    // Cortex-M parts have little or no data cache. The GC uses this to size gen0; a small
    // value lets the gen0 budget fall back to its minimum, which gets capped by the segment.
    return 0;
}

//
// Threads and time
//

void GCToOSInterface::FlushProcessWriteBuffers()
{
    PalFreeRTOS_FlushProcessWriteBuffers();
}

void GCToOSInterface::DebugBreak()
{
    __builtin_trap();
}

void GCToOSInterface::Sleep(uint32_t sleepMSec)
{
    PalFreeRTOS_Sleep(sleepMSec);
}

void GCToOSInterface::YieldThread(uint32_t switchCount)
{
    PalFreeRTOS_Yield();
}

uint64_t GCToOSInterface::GetCurrentThreadIdForLogging()
{
    return (uint64_t)(uintptr_t)PalFreeRTOS_GetCurrentTask();
}

uint32_t GCToOSInterface::GetCurrentProcessId()
{
    return 1;
}

int64_t GCToOSInterface::QueryPerformanceCounter()
{
    return (int64_t)PalFreeRTOS_GetTickCount64();
}

int64_t GCToOSInterface::QueryPerformanceFrequency()
{
    // QueryPerformanceCounter counts milliseconds.
    return 1000;
}

uint64_t GCToOSInterface::GetLowPrecisionTimeStamp()
{
    return PalFreeRTOS_GetTickCount64();
}

//
// Processors. No NUMA, no CPU groups, and the GC doesn't set any affinity.
//

uint32_t GCToOSInterface::GetTotalProcessorCount()
{
    return (uint32_t)PalFreeRTOS_GetCoreCount();
}

uint32_t GCToOSInterface::GetMaxProcessorCount()
{
    return (uint32_t)PalFreeRTOS_GetCoreCount();
}

uint32_t GCToOSInterface::GetCurrentProcessorNumber()
{
    return 0;
}

bool GCToOSInterface::CanGetCurrentProcessorNumber()
{
    return false;
}

bool GCToOSInterface::SetCurrentThreadIdealAffinity(uint16_t srcProcNo, uint16_t dstProcNo)
{
    return false;
}

bool GCToOSInterface::GetCurrentThreadIdealProc(uint16_t* procNo)
{
    return false;
}

bool GCToOSInterface::SetThreadAffinity(uint16_t procNo)
{
    return false;
}

bool GCToOSInterface::BoostThreadPriority()
{
    return false;
}

const AffinitySet* GCToOSInterface::SetGCThreadsAffinitySet(uintptr_t configAffinityMask, const AffinitySet* configAffinitySet)
{
    return nullptr;
}

bool GCToOSInterface::CanEnableGCNumaAware()
{
    return false;
}

bool GCToOSInterface::GetNumaInfo(uint16_t* total_nodes, uint32_t* max_procs_per_node)
{
    return false;
}

bool GCToOSInterface::CanEnableGCCPUGroups()
{
    return false;
}

bool GCToOSInterface::GetCPUGroupInfo(uint16_t* total_groups, uint32_t* max_procs_per_group)
{
    return false;
}

bool GCToOSInterface::GetProcessorForHeap(uint16_t heap_number, uint16_t* proc_no, uint16_t* node_no)
{
    return false;
}

bool GCToOSInterface::ParseGCHeapAffinitizeRangesEntry(const char** config_string, size_t* start_index, size_t* end_index)
{
    return false;
}

//
// Events
//

class GCEvent::Impl
{
public:
    void* m_event;
};

GCEvent::GCEvent()
  : m_impl(nullptr)
{
}

void GCEvent::CloseEvent()
{
    assert(m_impl != nullptr);
    PalFreeRTOS_DeleteEvent(m_impl->m_event);
    delete m_impl;
    m_impl = nullptr;
}

void GCEvent::Set()
{
    assert(m_impl != nullptr);
    PalFreeRTOS_SetEvent(m_impl->m_event);
}

void GCEvent::Reset()
{
    assert(m_impl != nullptr);
    PalFreeRTOS_ResetEvent(m_impl->m_event);
}

uint32_t GCEvent::Wait(uint32_t timeout, bool alertable)
{
    assert(m_impl != nullptr);
    return PalFreeRTOS_WaitEvent(m_impl->m_event, timeout) ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
}

bool GCEvent::CreateOSAutoEventNoThrow(bool initialState)
{
    assert(m_impl == nullptr);
    m_impl = new (nothrow) Impl();
    if (m_impl == nullptr)
    {
        return false;
    }

    m_impl->m_event = PalFreeRTOS_CreateEvent(false, initialState);
    if (m_impl->m_event == nullptr)
    {
        delete m_impl;
        m_impl = nullptr;
        return false;
    }

    return true;
}

bool GCEvent::CreateOSManualEventNoThrow(bool initialState)
{
    assert(m_impl == nullptr);
    m_impl = new (nothrow) Impl();
    if (m_impl == nullptr)
    {
        return false;
    }

    m_impl->m_event = PalFreeRTOS_CreateEvent(true, initialState);
    if (m_impl->m_event == nullptr)
    {
        delete m_impl;
        m_impl = nullptr;
        return false;
    }

    return true;
}

// No host, so host-aware and OS events are the same thing.
bool GCEvent::CreateAutoEventNoThrow(bool initialState)
{
    return CreateOSAutoEventNoThrow(initialState);
}

bool GCEvent::CreateManualEventNoThrow(bool initialState)
{
    return CreateOSManualEventNoThrow(initialState);
}
