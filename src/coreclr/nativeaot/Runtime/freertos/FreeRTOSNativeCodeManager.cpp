// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

//
// Placeholder code manager for FreeRTOS.
//
// It registers the managed code range and hands out the classlib functions, which is all a
// program needs as long as nothing walks the managed stack. GC stack scans, exception
// dispatch and hijacking all need real unwind and GC info decoding; until that exists
// (Phase 6), anything that asks for it fails fast instead of silently skipping frames,
// which would let the GC free live objects.
//

#include "common.h"
#include "CommonTypes.h"
#include "CommonMacros.h"
#include "daccess.h"
#include "PalLimitedContext.h"
#include "Pal.h"
#include "regdisplay.h"
#include "ICodeManager.h"
#include "holder.h"

extern "C" void RegisterCodeManager(ICodeManager * pCodeManager, PTR_VOID pvStartRange, uint32_t cbRange);
extern "C" bool RegisterUnboxingStubs(PTR_VOID pvStartRange, uint32_t cbRange);

static void FailStackWalkNotSupported()
{
    PalPrintFatalError("FreeRTOS: managed stack walking isn't implemented yet (GC stack scan, exceptions or hijack).\n");
    RhFailFast();
}

class FreeRTOSNativeCodeManager : public ICodeManager
{
    TADDR m_moduleBase;
    PTR_VOID m_pvManagedCodeStartRange;
    uint32_t m_cbManagedCodeRange;
    PTR_PTR_VOID m_pClasslibFunctions;
    uint32_t m_nClasslibFunctions;

    bool IsManagedCode(PTR_VOID address)
    {
        return (TADDR)address - (TADDR)m_pvManagedCodeStartRange < m_cbManagedCodeRange;
    }

public:
    FreeRTOSNativeCodeManager(TADDR moduleBase,
                              PTR_VOID pvManagedCodeStartRange, uint32_t cbManagedCodeRange,
                              PTR_PTR_VOID pClasslibFunctions, uint32_t nClasslibFunctions)
        : m_moduleBase(moduleBase),
          m_pvManagedCodeStartRange(pvManagedCodeStartRange), m_cbManagedCodeRange(cbManagedCodeRange),
          m_pClasslibFunctions(pClasslibFunctions), m_nClasslibFunctions(nClasslibFunctions)
    {
    }

    bool FindMethodInfo(PTR_VOID ControlPC, MethodInfo * pMethodInfoOut)
    {
        if (!IsManagedCode(ControlPC))
            return false;

        FailStackWalkNotSupported();
        return false;
    }

    bool IsSafePoint(PTR_VOID pvAddress) { FailStackWalkNotSupported(); return false; }
    bool IsFunclet(MethodInfo * pMethodInfo) { FailStackWalkNotSupported(); return false; }
    PTR_VOID GetFramePointer(MethodInfo * pMethodInfo, REGDISPLAY * pRegisterSet) { FailStackWalkNotSupported(); return NULL; }

    void EnumGcRefs(MethodInfo * pMethodInfo, PTR_VOID safePointAddress, REGDISPLAY * pRegisterSet,
                    GCEnumContext * hCallback, bool isActiveStackFrame)
    {
        FailStackWalkNotSupported();
    }

    bool UnwindStackFrame(MethodInfo * pMethodInfo, uint32_t flags, REGDISPLAY * pRegisterSet,
                          PInvokeTransitionFrame** ppPreviousTransitionFrame)
    {
        FailStackWalkNotSupported();
        return false;
    }

    uintptr_t GetConservativeUpperBoundForOutgoingArgs(MethodInfo * pMethodInfo, REGDISPLAY * pRegisterSet)
    {
        FailStackWalkNotSupported();
        return 0;
    }

    bool IsUnwindable(PTR_VOID pvAddress) { FailStackWalkNotSupported(); return false; }

    bool GetReturnAddressHijackInfo(MethodInfo * pMethodInfo, REGDISPLAY * pRegisterSet, PTR_PTR_VOID * ppvRetAddrLocation)
    {
        FailStackWalkNotSupported();
        return false;
    }

    PTR_VOID RemapHardwareFaultToGCSafePoint(MethodInfo * pMethodInfo, PTR_VOID controlPC) { FailStackWalkNotSupported(); return NULL; }
    bool EHEnumInit(MethodInfo * pMethodInfo, PTR_VOID * pMethodStartAddress, EHEnumState * pEHEnumState) { FailStackWalkNotSupported(); return false; }
    bool EHEnumNext(EHEnumState * pEHEnumState, EHClause * pEHClause) { FailStackWalkNotSupported(); return false; }
    PTR_VOID GetMethodStartAddress(MethodInfo * pMethodInfo) { FailStackWalkNotSupported(); return NULL; }

    // Only used for stack trace metadata and reflection, neither of which works without unwinding.
    PTR_VOID GetAssociatedData(PTR_VOID ControlPC) { return NULL; }

    PTR_VOID GetOsModuleHandle()
    {
        return (PTR_VOID)m_moduleBase;
    }

    void * GetClasslibFunction(ClasslibFunctionId functionId)
    {
        uint32_t id = (uint32_t)functionId;
        if (id >= m_nClasslibFunctions)
            return nullptr;

        return m_pClasslibFunctions[id];
    }
};

extern "C"
bool RhRegisterOSModule(void * pModule,
                        void * pvManagedCodeStartRange, uint32_t cbManagedCodeRange,
                        void * pvUnboxingStubsStartRange, uint32_t cbUnboxingStubsRange,
                        void ** pClasslibFunctions, uint32_t nClasslibFunctions)
{
    NewHolder<FreeRTOSNativeCodeManager> pCodeManager = new (nothrow) FreeRTOSNativeCodeManager((TADDR)pModule,
        pvManagedCodeStartRange, cbManagedCodeRange,
        pClasslibFunctions, nClasslibFunctions);

    if (pCodeManager == nullptr)
        return false;

    RegisterCodeManager(pCodeManager, pvManagedCodeStartRange, cbManagedCodeRange);

    if (!RegisterUnboxingStubs(pvUnboxingStubsStartRange, cbUnboxingStubsRange))
        return false;

    pCodeManager.SuppressRelease();
    return true;
}
