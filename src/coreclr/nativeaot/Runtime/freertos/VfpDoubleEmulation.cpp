// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

//
// Double precision VFP instructions done in software, for cores whose FPU is single precision
// only (Cortex-M33, Cortex-M4F).
//
// ILC compiles for linux-arm, where the FPU always has double precision, so managed code does
// double math with VFP instructions on d registers. On these cores those instructions are
// undefined and fault. The app's fault handler passes the fault to
// PalFreeRTOS_EmulateDoubleInstruction, which does the operation with the C library's soft-float
// routines (on the Pico 2, the SDK's coprocessor-backed ones by default), writes the result into
// the task's registers and resumes the task after the instruction.
//
// Only the forms RyuJIT emits for ARM32 are handled (see jit/instrsarm.h). Rounding is always to
// nearest and conversions to integers round toward zero and saturate, which is what .NET
// expects; FPSCR's rounding mode and exception flags are ignored.
//

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "PalFreeRTOS.h"

namespace
{
    // Words of a Cortex-M exception frame. An extended frame (the task was using the FPU) adds
    // s0-s15 and FPSCR after xPSR.
    enum { FramePc = 6, FrameXpsr = 7, FrameS0 = 8, FrameFpscr = 24 };

    const uint32_t ExcReturnThreadMode = 1u << 3;
    const uint32_t ExcReturnStandardFrame = 1u << 4;

    // xPSR's IT block state, split across two fields.
    const uint32_t XpsrItState = (3u << 25) | (0x3Fu << 10);

    // FPSCR's N, Z, C and V, as VCMP sets them.
    const uint32_t FpscrFlags = 0xF0000000u;
    const uint32_t FpscrLess = 0x80000000u;
    const uint32_t FpscrEqual = 0x60000000u;
    const uint32_t FpscrGreater = 0x20000000u;
    const uint32_t FpscrUnordered = 0x30000000u;

    const uint64_t DoubleSignBit = 0x8000000000000000ull;
    const uint64_t DoubleExponentBits = 0x7FF0000000000000ull;

    // Encodings with the register fields cleared (ARMv8-M ARM, floating-point data-processing).
    // Each mask keeps the D, N and M bits of the operands that are d registers. This FPU only
    // has d0-d15, so an instruction with one of those bits set doesn't match.
    const uint32_t ThreeDoublesMask = 0xFFF00FF0;
    const uint32_t VmulF64 = 0xEE200B00;
    const uint32_t VaddF64 = 0xEE300B00;
    const uint32_t VsubF64 = 0xEE300B40;
    const uint32_t VdivF64 = 0xEE800B00;

    const uint32_t TwoDoublesMask = 0xFFFF0FF0;
    const uint32_t VmovF64 = 0xEEB00B40;
    const uint32_t VabsF64 = 0xEEB00BC0;
    const uint32_t VnegF64 = 0xEEB10B40;
    const uint32_t VsqrtF64 = 0xEEB10BC0;
    const uint32_t VcmpF64 = 0xEEB40B40;
    const uint32_t VcmpZeroF64 = 0xEEB50B40;

    const uint32_t DoubleToSingleMask = 0xFFBF0FF0;
    const uint32_t VcvtF32F64 = 0xEEB70BC0;
    const uint32_t VcvtU32F64 = 0xEEBC0BC0;
    const uint32_t VcvtS32F64 = 0xEEBD0BC0;

    const uint32_t SingleToDoubleMask = 0xFFFF0FD0;
    const uint32_t VcvtF64F32 = 0xEEB70AC0;
    const uint32_t VcvtF64U32 = 0xEEB80B40;
    const uint32_t VcvtF64S32 = 0xEEB80BC0;

    // The interrupted task's s0-s31. s0-s15 are in the exception frame and go back into the FPU
    // on exception return; s16-s31 are in a copy the caller loads back.
    class TaskFloatRegisters
    {
    public:
        TaskFloatRegisters(uint32_t* frame, uint32_t* s16ToS31)
            : m_s0ToS15(frame + FrameS0), m_s16ToS31(s16ToS31)
        {
        }

        uint32_t& Single(unsigned index)
        {
            return index < 16 ? m_s0ToS15[index] : m_s16ToS31[index - 16];
        }

        float Float(unsigned index)
        {
            float value;
            memcpy(&value, &Single(index), sizeof(value));
            return value;
        }

        void SetFloat(unsigned index, float value)
        {
            memcpy(&Single(index), &value, sizeof(value));
        }

        // d<n> is s<2n> (low word) and s<2n+1>.
        uint64_t DoubleBits(unsigned index)
        {
            return (uint64_t)Single(2 * index + 1) << 32 | Single(2 * index);
        }

        void SetDoubleBits(unsigned index, uint64_t bits)
        {
            Single(2 * index) = (uint32_t)bits;
            Single(2 * index + 1) = (uint32_t)(bits >> 32);
        }

        double Double(unsigned index)
        {
            uint64_t bits = DoubleBits(index);
            double value;
            memcpy(&value, &bits, sizeof(value));
            return value;
        }

        void SetDouble(unsigned index, double value)
        {
            uint64_t bits;
            memcpy(&bits, &value, sizeof(bits));
            SetDoubleBits(index, bits);
        }

    private:
        uint32_t* m_s0ToS15;
        uint32_t* m_s16ToS31;
    };

    unsigned Field(uint32_t instruction, int shift)
    {
        return (instruction >> shift) & 0xF;
    }

    unsigned Bit(uint32_t instruction, int position)
    {
        return (instruction >> position) & 1;
    }

    bool IsNaN(double value)
    {
        uint64_t bits;
        memcpy(&bits, &value, sizeof(bits));
        return (bits & ~DoubleSignBit) > DoubleExponentBits;
    }

    uint32_t CompareFlags(double left, double right)
    {
        if (IsNaN(left) || IsNaN(right))
            return FpscrUnordered;
        if (left == right)
            return FpscrEqual;
        return left < right ? FpscrLess : FpscrGreater;
    }

    int32_t TruncateToInt32(double value)
    {
        if (IsNaN(value))
            return 0;
        if (value >= 2147483648.0)
            return INT32_MAX;
        if (value <= -2147483649.0)
            return INT32_MIN;
        return (int32_t)value;
    }

    uint32_t TruncateToUInt32(double value)
    {
        if (IsNaN(value) || value <= -1.0)
            return 0;
        if (value >= 4294967296.0)
            return UINT32_MAX;
        return (uint32_t)value;
    }

    // d registers are D:Vd, N:Vn and M:Vm, which the masks above limit to Vd, Vn and Vm.
    bool ExecuteOnDoubles(uint32_t instruction, TaskFloatRegisters& registers, uint32_t& fpscr)
    {
        unsigned d = Field(instruction, 12);
        unsigned n = Field(instruction, 16);
        unsigned m = Field(instruction, 0);

        switch (instruction & ThreeDoublesMask)
        {
        case VmulF64:
            registers.SetDouble(d, registers.Double(n) * registers.Double(m));
            return true;
        case VaddF64:
            registers.SetDouble(d, registers.Double(n) + registers.Double(m));
            return true;
        case VsubF64:
            registers.SetDouble(d, registers.Double(n) - registers.Double(m));
            return true;
        case VdivF64:
            registers.SetDouble(d, registers.Double(n) / registers.Double(m));
            return true;
        }

        switch (instruction & TwoDoublesMask)
        {
        case VmovF64:
            registers.SetDoubleBits(d, registers.DoubleBits(m));
            return true;
        case VabsF64:
            registers.SetDoubleBits(d, registers.DoubleBits(m) & ~DoubleSignBit);
            return true;
        case VnegF64:
            registers.SetDoubleBits(d, registers.DoubleBits(m) ^ DoubleSignBit);
            return true;
        case VsqrtF64:
            registers.SetDouble(d, sqrt(registers.Double(m)));
            return true;
        case VcmpF64:
            fpscr = (fpscr & ~FpscrFlags) | CompareFlags(registers.Double(d), registers.Double(m));
            return true;
        case VcmpZeroF64:
            fpscr = (fpscr & ~FpscrFlags) | CompareFlags(registers.Double(d), 0.0);
            return true;
        }

        return false;
    }

    // s registers are Vd:D and Vm:M.
    bool ExecuteConversion(uint32_t instruction, TaskFloatRegisters& registers)
    {
        unsigned sd = Field(instruction, 12) << 1 | Bit(instruction, 22);
        unsigned dm = Field(instruction, 0);

        switch (instruction & DoubleToSingleMask)
        {
        case VcvtF32F64:
            registers.SetFloat(sd, (float)registers.Double(dm));
            return true;
        case VcvtU32F64:
            registers.Single(sd) = TruncateToUInt32(registers.Double(dm));
            return true;
        case VcvtS32F64:
            registers.Single(sd) = (uint32_t)TruncateToInt32(registers.Double(dm));
            return true;
        }

        unsigned dd = Field(instruction, 12);
        unsigned sm = Field(instruction, 0) << 1 | Bit(instruction, 5);

        switch (instruction & SingleToDoubleMask)
        {
        case VcvtF64F32:
            registers.SetDouble(dd, (double)registers.Float(sm));
            return true;
        case VcvtF64U32:
            registers.SetDouble(dd, (double)registers.Single(sm));
            return true;
        case VcvtF64S32:
            registers.SetDouble(dd, (double)(int32_t)registers.Single(sm));
            return true;
        }

        return false;
    }
}

// Called by PalFreeRTOS_EmulateDoubleInstruction with the task's s16-s31.
extern "C"
{
    static __attribute__((used)) bool EmulateDoubleInstruction(uint32_t* frame, uint32_t excReturn, uint32_t* s16ToS31)
    {
        // Managed code only runs in tasks. A task has used the FPU before any instruction reads
        // a d register, so its frame is the extended one.
        if ((excReturn & ExcReturnThreadMode) == 0 || (excReturn & ExcReturnStandardFrame) != 0)
            return false;

        // Resuming inside an IT block would also mean advancing its state, and RyuJIT doesn't
        // put VFP instructions in IT blocks.
        if ((frame[FrameXpsr] & XpsrItState) != 0)
            return false;

        const uint16_t* pc = (const uint16_t*)frame[FramePc];
        uint32_t instruction = (uint32_t)pc[0] << 16 | pc[1];

        TaskFloatRegisters registers(frame, s16ToS31);
        if (!ExecuteOnDoubles(instruction, registers, frame[FrameFpscr]) && !ExecuteConversion(instruction, registers))
            return false;

        frame[FramePc] += 4;
        return true;
    }
}

// The core doesn't stack s16-s31 on exception entry, so they still hold the task's values here.
// Copies them to the stack for EmulateDoubleInstruction and loads the copy back afterwards.
// Naked, so no compiler-generated save and restore of s16-s31 can come after the load. The copy
// is an FPU instruction, which also makes the core write the task's lazily saved s0-s15 and
// FPSCR into the frame before EmulateDoubleInstruction reads them.
extern "C" __attribute__((naked)) bool PalFreeRTOS_EmulateDoubleInstruction(uint32_t* frame, uint32_t excReturn)
{
    __asm volatile(
        "push {r4, lr}\n"           // r4 only keeps the stack 8-byte aligned
        "sub sp, sp, #64\n"
        "vstm sp, {s16-s31}\n"
        "mov r2, sp\n"
        "bl EmulateDoubleInstruction\n"
        "vldm sp, {s16-s31}\n"
        "add sp, sp, #64\n"
        "pop {r4, pc}\n");
}
