# FreeRTOS NativeAOT ARM32 Support - Implementation Status

## Overview

This document tracks the implementation status of NativeAOT runtime support for FreeRTOS on ARM32 (Cortex-M) bare-metal systems.

## Target Configuration

- **Platform**: FreeRTOS (bare-metal RTOS)
- **Architecture**: ARM32 (Cortex-M series)
- **Board**: Raspberry Pi Pico 2 (RP2350, Cortex-M33) with the Pico SDK
- **Toolchain**: ARM GNU Toolchain (arm-none-eabi-gcc)
- **Host Build**: Windows x64
- **Target Build**: Cross-compilation to ARM32 bare-metal

## Build Configuration

CMake defines:
- `CLR_CMAKE_TARGET_FREERTOS=1` - Identifies FreeRTOS target platform
- `TARGET_FREERTOS=1` - Target platform preprocessor define
- `FEATURE_NATIVEAOT_FREERTOS=1` - Feature flag for FreeRTOS-specific code
- `NO_STRESS_LOG=1` - Disables StressLog (not supported on bare-metal)

## Phase 1: Build System Configuration ✅ COMPLETE

**Status**: Fully implemented and working

**Key Changes**:
- Added FreeRTOS as a recognized target OS in CMake
- Created `freertos.arm.Debug` and `freertos.arm.Release` configurations
- Set up cross-compilation support with ARM GNU Toolchain
- Configured proper HOST vs TARGET distinction for cross-compilation

**Files Modified**:
- `eng/native/functions.cmake` - Added FreeRTOS OS detection
- `eng/native/configurecompiler.cmake` - FreeRTOS compiler flags
- `src/coreclr/CMakeLists.txt` - FreeRTOS-specific component exclusions
- Build scripts for FreeRTOS target

## Phase 2: Core Type System ✅ COMPLETE

**Status**: Fully implemented and working

**Key Changes**:
- Implemented ARM32 `CONTEXT` structure for exception handling
- Created FreeRTOS PAL headers (PalFreeRTOS.h, NativeContext.h)
- Configured FreeRTOS-specific include paths
- Added basic type definitions and constants

**Files Created**:
- `src/coreclr/nativeaot/Runtime/freertos/PalFreeRTOS.h`
- `src/coreclr/nativeaot/Runtime/freertos/NativeContext.h`
- `src/coreclr/nativeaot/Runtime/freertos/PalFreeRTOS.cpp`

**Files Modified**:
- `src/coreclr/pal/inc/pal.h` - Added ARM32 CONTEXT structure
- `src/coreclr/nativeaot/Runtime/pal.h` - FreeRTOS platform detection

## Phase 3: PAL Implementation ✅ COMPLETE

**Status**: Fully implemented - all C/C++ code compiles successfully

### Build Results (Phase 3)
- **74/77 files** compiled successfully (100% C/C++ success rate)
- **3 assembly files** excluded at Phase 3 (resolved in Phase 4)
- **4 static libraries** created:
  - `libRuntime.WorkstationGC.a`
  - `libRuntime.ServerGC.a`
  - `libstandalonegc-disabled.a`
  - `libstandalonegc-enabled.a`

### Key Fixes Implemented

#### 1. Platform Abstraction Layer (minipal)
**Files Modified**:
- `src/native/minipal/mutex.c` - FreeRTOS mutex stubs (a real FreeRTOS mutex since Phase 7)
- `src/native/minipal/time.c` - FreeRTOS time stubs
- `src/native/minipal/guid.c` - Cross-compilation fixes
- `src/native/minipal/cpuid.h` - Cross-compilation fixes
- `src/coreclr/minipal/CMakeLists.txt` - FreeRTOS configuration

#### 2. Type System Compatibility
**Files Modified**:
- `src/coreclr/gc/env/gcenv.structs.h` (lines 21-25)
  - Added pthread stubs for bare-metal newlib-nano
  ```c
  #if defined(TARGET_FREERTOS) && !defined(_POSIX_THREADS)
  typedef uint32_t pthread_t;
  inline pthread_t pthread_self(void) { return 1; }
  inline int pthread_equal(pthread_t t1, pthread_t t2) { return t1 == t2; }
  #endif
  ```
  Since Phase 7, `pthread_self` returns the current task (`GetCurrentThreadId`), so the
  runtime's lock owner checks tell tasks apart.

- `src/coreclr/gc/env/gcenv.interlocked.h/inl`
  - Added ARM32-specific Interlocked overloads for int32_t (long int) vs int compatibility

- `src/coreclr/gc/env/gcenv.base.h`
  - Added std::min/max overloads for unsigned int vs unsigned long conflicts

#### 3. Windows API Compatibility Layer
**Files Modified**:
- `src/coreclr/pal/inc/rt/palrt.h` - Extensive additions:
  - CPU intrinsics: `YieldProcessor()`, `BitScanForward()`, `BitScanReverse64()`
  - String functions: `_vsnprintf_s()`, `_snprintf_s()`
  - Error codes: `NOERROR`, `ERROR_TIMEOUT`, `HRESULT_FROM_WIN32()`
  - Function types: `HijackFunc` typedef
  - min/max template overloads

#### 4. StressLog Disabling
**Files Modified**:
- `src/coreclr/nativeaot/Runtime/inc/stressLog.h` (after line 772)
  - Added comprehensive stubs for NO_STRESS_LOG mode
  - Defined all log level constants (LL_INFO10000, etc.)
  - Defined all facility constants (LF_ALWAYS, LF_STACKWALK, etc.)
  - Stubbed out all STRESS_LOG macros

#### 5. Component Exclusions
**Files Modified**:
- `src/coreclr/nativeaot/Runtime/CMakeLists.txt`
  - Line 59-62: Excluded DebugHeader.cpp (requires StressLog types)
  - Line 82-84: Excluded AsmOffsetsVerify.cpp (back in the build since Phase 7; it's compile-time checks)
  - Line 163: Added `-DNO_STRESS_LOG` definition
  - Assembly files: Re-enabled in Phase 4 (see Phase 4 section)

- `src/coreclr/CMakeLists.txt`
  - Lines 143-145: Excluded debug-pal (requires Windows.h)
  - Line 319: Excluded unwinder and interop (require POSIX features)

#### 6. Function Pointer Type Fixes
**Files Modified**:
- `src/coreclr/nativeaot/Runtime/thread.cpp`
  - Removed `&` operator from hijack function references (lines 595, 716, 757)
  - Added cast for PalNtCurrentTeb (line 1350)
  - Disabled offset assertion for FreeRTOS (line 278)

- `src/coreclr/nativeaot/Runtime/MiscHelpers.cpp`
  - Added cast from int32_t* to int* (line 456)

- `src/coreclr/nativeaot/Runtime/gcenv.ee.cpp`
  - Changed ScanFunc* to promote_func* with casts (lines 94, 110, 115, 122)

### Known Limitations (Phase 3)

1. **StressLog Disabled**: Debug logging not available on bare-metal
2. **Threading Limited**: Single-threaded runtime, FreeRTOS task integration pending
3. **Time Functions Stubbed**: Return placeholder values, need FreeRTOS tick integration
4. **Hardware Exceptions Not Implemented**: ARM Cortex-M exception handling pending

Note: Assembly helper limitations were resolved in Phase 4. Time, threading primitives and
hardware exceptions were filled in during Phases 5 and 6.

### Build Warnings

Minor warnings remaining (acceptable for cross-compilation):
- Macro redefinitions (S_OK, E_FAIL) - harmless duplicates
- offsetof with non-standard-layout types - acceptable for runtime structures
- Integer overflow in DECOMMISSIONED_VALUE - intentional poison values

## Phase 4: Assembly Helpers ✅ COMPLETE

**Status**: Fully implemented - all 9 ARM assembly files compile and link successfully

### Approach: Include-Path Shim (Not File Duplication)

Rather than creating 9 duplicate FreeRTOS-specific assembly files, Phase 4 took a much cleaner approach: **reuse the existing assembly files unchanged** by fixing the cross-compilation issues that prevented them from building.

The existing ARM assembly files (`arm/*.S` and `runtime/arm/*.S`) build for bare metal as they are, since they use standard GAS syntax and AAPCS calling conventions. (Two things did have to change later, in Phase 7: the interface dispatch stubs and the interop thunk stub kept values below sp, which an interrupt overwrites on a Cortex-M.) The build problems were:

1. **Assembly macros not found** during cross-compilation (HOST_ARM check)
2. **Wrong struct offsets** generated for 32-bit target (HOST_64BIT leak)
3. **FPU flags missing** from assembler invocation
4. **GAS macro parsing** difference with arm-none-eabi toolchain

### Key Fixes Implemented

> **Phase 5 update:** fixes 1 and 2 below were symptoms of the configure treating the
> x64 build machine as the host. With HOST set to FreeRTOS/ARM, `HOST_ARM` is defined and
> `HOST_64BIT` isn't, so the `-UHOST_64BIT` workaround was removed. The asm shim stays for
> emulated TLS, no-PLT and `GLOBAL_LABEL`. See "HOST == TARGET" in the design decisions doc.

#### 1. Include-Path Shim for Assembly Macros
**Problem**: `unix/unixasmmacros.inc` includes ARM-specific macros only when `HOST_ARM` is defined. Cross-compiling from x64 defines `HOST_AMD64`, so ARM macros were never included.

**Solution**: Created `freertos/unixasmmacros.inc` shim that is found first via include path ordering (`freertos/` before `unix/`). The shim redirects to `freertos/asmmacros.inc` which:
- Force-includes `unixasmmacrosarm.inc` (bypassing the `HOST_ARM` check)
- Overrides `INLINE_GETTHREAD` to use `RhpGetThread()` (emulated TLS for bare-metal)
- Overrides `INLINE_GET_TLS_VAR` and `INLINE_GET_ALLOC_CONTEXT_BASE`
- Overrides `GLOBAL_LABEL` to handle GAS quoted-string concatenation

**Files Created**:
- `src/coreclr/nativeaot/Runtime/freertos/unixasmmacros.inc` - Shim redirect
- `src/coreclr/nativeaot/Runtime/freertos/asmmacros.inc` - FreeRTOS macro overrides

#### 2. AsmOffsets.inc Cross-Compilation Fix
**Problem**: `AsmOffsets.h` uses `#ifdef HOST_64BIT` to select between 32/64-bit struct offsets. Cross-compiling from x64 defines `HOST_64BIT`, generating wrong 64-bit offsets for ARM32 target (e.g., `OFFSETOF__Array__m_Length` was `0x8` instead of `0x4`).

**Solution**: Modified `Full/CMakeLists.txt` to add `-UHOST_64BIT` to the AsmOffsets.inc preprocessor command for 32-bit targets (ARM, i386).

**File Modified**:
- `src/coreclr/nativeaot/Runtime/Full/CMakeLists.txt`

#### 3. FPU Flags for Assembly Compilation
**Problem**: The toolchain file set `-mfloat-abi=hard -mfpu=fpv4-sp-d16` for C/C++ compilation but not for ASM. Assembly files using `vpush`/`vpop`/`vldr` (FPU register save/restore) failed with "selected FPU does not support instruction".

**Solution**: Added FPU flags to `CMAKE_ASM_FLAGS_INIT` in the toolchain file.

**File Modified**:
- `eng/common/cross/toolchain.freertos-windows.cmake`

#### 4. GLOBAL_LABEL Macro Override
**Problem**: GAS on arm-none-eabi splits `"QuotedString"\MacroParam` into two arguments (e.g., `GLOBAL_LABEL "RhpAssignRefAvLocation"\EXPORT_REG_NAME` in WriteBarriers.S). The original `GLOBAL_LABEL` macro only accepts one parameter.

**Solution**: Overrode `GLOBAL_LABEL` in `freertos/asmmacros.inc` to accept an optional second argument and concatenate them.

#### 5. Emulated TLS for Bare-Metal
**Problem**: Bare-metal has no ELF TLS support (`__tls_get_addr` requires a dynamic linker).

**Solution**: Added `FEATURE_EMULATED_TLS=1` define. The `INLINE_GETTHREAD` macro now calls `RhpGetThread()` which returns `&tls_CurrentThread` — a global that works correctly for single-threaded bare-metal.

**File Modified**:
- `src/coreclr/nativeaot/Runtime/CMakeLists.txt` - Added `FEATURE_EMULATED_TLS=1`, re-enabled assembly files, added `unix/` include directory

### Build Results

- **All 9 assembly files** compile successfully:
  1. WriteBarriers.S - GC write barriers and card table updates
  2. AllocFast.S - Fast path object and array allocation
  3. StubDispatch.S - Interface dispatch stubs
  4. GcProbe.S - GC suspension points
  5. PInvoke.S - Managed-to-native transitions
  6. ExceptionHandling.S - Exception dispatch and funclet calls
  7. UniversalTransition.S - Universal transition thunks
  8. MiscStubs.S - Stack probing
  9. InteropThunksHelpers.S - Interop common stub

- **4 static libraries** produced:
  - `libRuntime.WorkstationGC.a` (5.9 MB, 1774 text symbols)
  - `libRuntime.ServerGC.a` (8.7 MB, 2596 text symbols)
  - `libstandalonegc-disabled.a`
  - `libstandalonegc-enabled.a`

- **AsmOffsets.inc** verified correct for ARM32:
  - `OFFSETOF__Array__m_Length` = `0x4` (was incorrectly `0x8`)
  - `OFFSETOF__Thread__m_ThreadStateFlags` = `0x2c` (was incorrectly `0x40`)

### Key Exported Symbols Verified

All critical runtime entry points are present in the libraries:
- `RhpAssignRef`, `RhpCheckedAssignRef` (write barriers)
- `RhpNewFast` (fast allocation)
- `RhpGcPoll` (GC suspension)
- `RhpPInvoke` (P/Invoke transitions)
- `RhpThrowEx` (exception throwing)
- `RhpStackProbe` (stack probing)
- `RhCommonStub` (interop)
- `RhpInterfaceDispatchSlow` (interface dispatch)
- `RhpUniversalTransition` (universal transitions)

## Phase 5: End-to-End Linking and Minimal Execution - COMPLETE

**Status**: Runs on a Raspberry Pi Pico 2 (RP2350, Cortex-M33) under FreeRTOS. Details, the
problems found on the way and the decisions behind the fixes are in the
[Phase 5 plan](freertos-phase5-plan.md).

- The Pico 2 sample (`src/coreclr/nativeaot/freertos/pico2-hello/`, see its README) builds
  the C# app in `App/` with ILC for linux-arm, links it with the runtime libraries, the Pico
  SDK and FreeRTOS, and runs managed `Main` in a FreeRTOS task.
- ILC's method tables (about 64 KB in the sample) and string literals (about 45 KB) stay in
  flash instead of being unpacked into RAM. ILC built from this repo has
  `--readonly-method-tables` and `--readonly-string-literals` options, which the sample
  builds ILC for and uses with dehydration off. ILC gives each literal its identity hash
  code at compile time, but a `lock` on a literal writes its object header. The RP2350 drops
  writes to flash without any error, so the sample makes flash read-only with the MPU
  (`flash_guard.c`), which turns such a write into a fault that the crash log explains. The
  sample also makes CA2002, a `lock` on any string, a build error (`App/.globalconfig`).
- The runtime's FreeRTOS layer: `PalFreeRTOS.cpp` (runtime PAL), `PalFreeRTOSGlue.c`
  (FreeRTOS calls, compiled by the app against its own `FreeRTOSConfig.h`),
  `SystemNativeFreeRTOS.cpp` (System.Native imports) and `gc/freertos/gcenv.freertos.cpp`
  (GC OS layer over a fixed heap the app sets aside).
- Verified on the board: startup, allocation, GC with compaction, managed exceptions (throw,
  catch, filters, finally across frames, runtime-thrown exceptions),
  `NullReferenceException` for null field reads and writes, double math (emulated),
  `Console.WriteLine` and `Console.ReadLine`, stack overflow detection, .NET's message for
  an unhandled exception, and P/Invoke into C (blinking the LED through the SDK's GPIO
  functions; the library has to be listed under `DirectPInvoke`).
- The GC scales its LOH threshold to the small segments a fixed heap gives it, so live
  objects can fill most of the SOH segment (about 100 KB of 128 KB in the sample).

## Phase 6: Hardware Exception Support - COMPLETE

**Status**: Stack walking, managed exceptions, null references, double precision
instructions and stack overflow detection work, and the faults that don't become managed
exceptions are the same ones Linux doesn't turn into them either. See the
[Phase 5 plan](freertos-phase5-plan.md), Step 7.

### Done

1. **Stack walking**: the Unix code manager (`unix/UnixNativeCodeManager.cpp`) with the
   bundled llvm-libunwind built for bare metal. ILC emits ARM EHABI unwind tables, and
   libunwind finds them through the linker's `__exidx_start`/`__exidx_end`.
2. **Exception dispatch**: managed throw, catch, filter and finally work unchanged from Linux
   once the runtime uses 4-byte enums like ILC does (`-fno-short-enums`).
3. **Faults to managed exceptions**: `PalFreeRTOS_HandleFault`, called by the app's
   HardFault handler, runs the same `RhpHardwareExceptionHandler` as Linux and rewrites the
   stacked exception frame so the exception return raises the managed exception through
   `RhpThrowHwEx`.
4. **Making null dereferences fault**: chip specific. On the RP2350 address 0 is the
   bootrom, so the Pico 2 sample locks both cores out of it (`rom_guard.c`).
5. **Double precision instructions**: the M33's FPU is single precision only, so the double
   precision VFP instructions ILC emits are undefined. The app's fault handler passes them to
   `PalFreeRTOS_EmulateDoubleInstruction` (`VfpDoubleEmulation.cpp`), which does them in
   software and resumes the task.
6. **Stack overflow**: the FreeRTOS port sets the M33's PSPLIM to the bottom of each task's
   stack, so an overflow is a fault (STKOF) before anything below the stack gets written. The
   app's fault handler logs which task overflowed and ends the run, the way a stack overflow
   ends a .NET process.
7. **Other fault kinds**: NativeAOT on Linux only turns SIGSEGV and SIGFPE into managed
   exceptions, and ARM32 code never raises SIGFPE, so null references are the only faults
   that need to become managed exceptions. ILC's ARM32 code divides through CoreLib helpers
   (`Math.DivInt32` and the rest) that throw `DivideByZeroException` and `OverflowException`
   themselves, and the M33 doesn't trap on division anyway. Unaligned data doesn't fault
   either: ILC only uses single-register loads and stores for data, which the M33 does at
   any address as long as nothing sets `CCR.UNALIGN_TRP`, and it moves floats and doubles
   that may be unaligned through integer registers. A precise data fault above 4 KB in
   managed code fails fast as an access violation, as on Linux. Everything else, such as an
   unaligned `Interlocked` call, a double read through a plain pointer at an odd address or
   a fault in native code, ends the run through the app's crash handler, as it ends the
   process on Linux. The Pico 2 sample checks division, a null reference that faults inside
   the write barrier, and unaligned loads and stores.

## Phase 7: Threading Integration - COMPLETE

**Status**: `Thread.Start`, `lock`, `Join` and `Thread.Priority` work, ended threads give
their memory back, a GC stops threads that are busy in managed code, and the thread pool,
timers and `async`/`await` work, with managed threads on both of the Pico 2's cores. See the
[Phase 5 plan](freertos-phase5-plan.md), Step 7.

### Done

1. **Threads are tasks**: `SystemNative_CreateThread` (in `PalFreeRTOS.cpp`) starts a FreeRTOS
   task. When the thread returns, the task detaches from the runtime, which runs the managed
   exit callback that `Join` waits on (Unix does this from a pthread key destructor), frees its
   emulated TLS and has the timer task delete it.
2. **Per-task TLS**: the glue's `__emutls_get_address` keeps each task's thread-locals in a
   FreeRTOS TLS slot.
3. **Runtime locks**: minipal's mutex, behind `Crst`, the GC's critical sections and the
   handle table, is a FreeRTOS recursive mutex. It used to be a no-op.
4. **Events and `LowLevelMonitor`**: event groups and recursive mutexes, from Phase 5.
5. **Heap room for threads**: the GC's mark list is 4 KB instead of 32 KB (or more), so the
   Pico 2 sample has room for a few 8 KB thread stacks.
6. **GC suspension**: `PalHijack` reads a switched-out task's registers from its stack with
   the scheduler suspended, then redirects it to `RhpSuspendRedirected` at a GC safe point or
   hijacks its return address anywhere else, like Windows does after `SuspendThread`. See the
   runtime PAL's README.
7. **Thread pool, timers and `async`/`await`**: two more System.Native imports
   (`GetSystemTimeAsTicks`, `GetCpuUtilization`), thread stack requests capped at
   `NATIVEAOT_TASK_STACK_SIZE` (CoreLib asks for 256 KB for the pool's gate thread), and RAM:
   GC segments sized to fit the heap, so the sample's GC heap went from 256 KB to 224 KB with
   the same segments.
8. **Tasks at different priorities**: between checks, the GC's suspend loop blocks for a tick
   (`minipal_microdelay`) instead of spinning, so a GC started from a higher priority task
   lets lower priority ones run to where it can stop them. Spinning there used to hang.
   `Thread.Yield` from a task raised above the runtime's threads blocks for a tick too, since
   `taskYIELD` wouldn't let them run and `Thread.Start` waits for the new thread with it.
9. **Interrupts in the interface dispatch stubs**: the ARM stubs kept two of the call's
   arguments below sp for a few instructions, and a Cortex-M stacks an interrupt's registers
   right there. With threads switching, about one interface call in 8000 got an interrupt's
   stacked PC and xPSR as arguments, and a null one crashed the thread pool check now and
   then. The stubs, and the universal transition their slow path uses, push instead now.
10. **Callbacks from C**: `Marshal.GetFunctionPointerForDelegate` works. Its thunks needed
    `PalVirtualProtect`, `PalFlushInstructionCache`, the thunk context's thread-local and
    `SystemNative_Calloc`, and a block of them is 8 KB instead of 64 KB. The thunks had the
    dispatch stubs' bug too, handing `RhCommonStub` their data below sp; now they push it.
    With an FPU, that only bit a task without FPU state, so the sample's check clears
    `CONTROL.FPCA` before each call and adds a 10 us timer interrupt. With the old thunks it
    crashed in all 5 runs.
11. **`Thread.Priority`**: sets the task's FreeRTOS priority, with `Normal` at
    `tskIDLE_PRIORITY + 1` and one FreeRTOS priority per step (`BelowNormal` and `Lowest`
    share the idle priority). CoreLib's Unix code used to keep the value to itself; now it
    records each thread's OS thread id on the thread and passes it to new runtime calls,
    `RhSetThreadPriority` and `RhGetThreadPriority`, which do nothing on Linux, like before.

### Multi-core

Done in four steps:
  1. **Done**: the Pico 2 sample runs the FreeRTOS SMP kernel on both cores (at first with
     every task it started pinned to core 0). The glue gives each runtime task the core
     affinity of the task that started it. The crash log resets core 1 before it writes flash.
  2. **Done**: core 1 is safe for managed code in the Pico 2 sample. `main.c` locks core 1
     out of the bootrom and flash when it starts, like core 0, and the ROM guard only changes
     the calling core's bit of `ACCESSCTRL_ROM`. A crash on core 1 hands off to core 0 with an
     NMI, and core 0 saves the log. The `malloc` lock needed no change: suspending the
     scheduler holds a spinlock both cores share.
  3. **Done**: a GC stops a thread running on the other core. `PalHijack` reads the registers
     of a switched-out task, and a running one has none saved, so the glue suspends it with
     `vTaskSuspend`, which has that core switch it out, and resumes it afterwards.
     `FlushProcessWriteBuffers` (the runtime's and the GC's) switches out whatever each other
     core is running the same way. `PalGetProcessCpuCount` and the GC report the cores the
     runtime's tasks can run on, 2 in the sample, which no longer pins anything: Main's task
     starts on core 0 to lock it down and then lets go. The existing checks now spread threads
     over both cores; the busy thread checks stopped a thread on the other core in every run.
  4. **Done**: the Pico 2 sample checks two threads on different cores at once. They take the
     same lock, count with 32-bit and 64-bit `Interlocked` calls, and allocate while checking
     the objects they keep, so GCs start on both cores. Each check reads SIO's CPUID register to
     make sure the threads ran on both cores. A probe build showed the threads really overlap:
     without the lock, or with plain increments, the counts came out 25% to 50% short.

### RAM

Each thread takes about 9 KB of the Pico 2 sample's 223 KB `malloc` heap, and about 122 KB is
left after its checks, room for about thirteen more. The thread pool keeps a worker per core,
and a work item that blocks makes it add another.

## Phase 8: Testing and Validation ⏳ PENDING

**Status**: Not started

**Objective**: Comprehensive testing on real hardware and emulators

### Test Scenarios

1. **Basic Execution**: "Hello World" from managed code on bare-metal
2. **Memory Management**: Allocation, GC collection cycles, heap stress
3. **Exception Handling**: Managed throw/catch, hardware fault recovery
4. **Threading**: Multi-task managed code (after Phase 7)
5. **P/Invoke**: Managed code calling native C functions (GPIO, UART)
6. **Performance**: Benchmark allocation, GC, dispatch overhead

### Target Boards

- Raspberry Pi Pico 2 (RP2350, Cortex-M33, 520 KB SRAM, 4 MB flash), the board everything
  has been tested on so far

## Build Instructions

### Prerequisites

- ARM GNU Toolchain 13.3.1 or later
- CMake 3.20 or later
- Ninja build system
- For the Pico 2 sample: the Pico SDK, Raspberry Pi's FreeRTOS kernel fork, the .NET SDK and
  picotool (see the [Quick Start Guide](freertos-quickstart.md))

### Building for FreeRTOS

From the repository root (`build.cmd -os freertos` needs Visual Studio 2022, so this
configures with CMake directly):

```bash
# Configure once, for FreeRTOS ARM32 Debug
cmake -G Ninja -S src/coreclr -B artifacts/obj/coreclr/freertos.arm.Debug \
  -DCLR_CMAKE_HOST_ARCH=arm -DCLR_CMAKE_TARGET_OS=freertos -DCLR_CMAKE_TARGET_ARCH=arm \
  "-DCMAKE_TOOLCHAIN_FILE=$PWD/eng/common/cross/toolchain.freertos-windows.cmake" \
  -DCMAKE_BUILD_TYPE=Debug -DCLI_CMAKE_FALLBACK_OS=freertos \
  -DCLR_CMAKE_PGO_INSTRUMENT=0 -DCLR_CMAKE_PGO_OPTIMIZE=0 -DCLR_DOTNET_RID=freertos-arm

# Build (and rebuild after changes)
ninja -C artifacts/obj/coreclr/freertos.arm.Debug nativeaot/all

# The libraries are in:
# artifacts/obj/coreclr/freertos.arm.Debug/nativeaot/Runtime/Full/
```

The toolchain path has to be absolute: CMake looks for a relative one in the build and source
folders, not the current one. `$PWD` gives that in bash and PowerShell, as long as the argument
is in double quotes (PowerShell doesn't expand variables in an unquoted argument that starts
with `-`). In PowerShell, continue lines with a backtick instead of a backslash.

For Release, configure a `freertos.arm.Release` folder with `-DCMAKE_BUILD_TYPE=Release`.

### Current Build Output

Static libraries (Phase 3 complete):
- `libRuntime.WorkstationGC.a` - Workstation GC configuration
- `libRuntime.ServerGC.a` - Server GC configuration
- `libstandalonegc-disabled.a` - Standalone GC disabled
- `libstandalonegc-enabled.a` - Standalone GC enabled

## Current Known Issues and Limitations

1. **ILC targets linux-arm**: the app is compiled for linux-arm, and its ARM attributes are
   patched at link time. ILC has no FreeRTOS target yet. The sample uses ILC built from this
   repo, for `--readonly-method-tables` and `--readonly-string-literals`, from the FreeRTOS
   ILC package. CoreLib (with TypeLoader, Reflection.Execution and StackTraceMetadata), built
   from this repo for linux-arm against the FreeRTOS runtime's `AsmOffsets.cs`, comes from
   the FreeRTOS runtime package along with the runtime libraries (see
   [packaging](freertos-packaging.md)). ILC's JIT and the other framework libraries still come
   from the SDK's packages. Someone has to build the two packages from this repo first.
   With them, an app outside this repo can use the board SDK, `Pico2.Sdk`, an MSBuild project
   SDK in a separate repo that isn't published yet: `dotnet new pico2` creates the app, and
   `dotnet build` builds it. The same repo has the start of a hardware library,
   `Pico2.Hardware`, with GPIO pins, pin events and a `System.Device.Gpio` driver. Device
   bindings that create their own `new GpioController()` don't link yet, because its board
   detection needs `SystemNative_*` functions the runtime doesn't have.
2. **Double precision is slow**: the M33's FPU is single precision only, so every double
   precision VFP instruction from ILC faults and is emulated, about 2 us each on the Pico 2.
   Double-heavy code runs roughly 50 times slower than the same code on `float`. The Pico 2
   sample's default double routines also flush subnormals to zero; build with
   `-DPICO_DEFAULT_DOUBLE_IMPL=compiler` for IEEE 754 subnormals (9 KB more RAM). A
   `Pico2.Sdk` app sets `PicoDoubleImplementation` to `compiler` instead.
3. **Console isn't a terminal**: there's no file system, and stdin, stdout and stderr aren't
   terminals, so `Console` treats them as redirected. `Console.ReadLine` works, but typed
   input isn't echoed and `Console.ReadKey` throws `InvalidOperationException`.
4. **Null reference detection is chip specific**: each board needs a way to make low
   addresses fault (the Pico 2 sample's `rom_guard.c`).
5. **No StressLog**: debug logging is disabled for bare metal.
6. **Recursion gets half the stack**: `RuntimeHelpers.TryEnsureSufficientExecutionStack`,
   which Regex and System.Text.Json check before recursing, keeps 64 KB in reserve on 32-bit
   targets, but only half the stack when the stack is smaller than 128 KB
   (`RuntimeHelpers.NativeAot.cs`, changed for FreeRTOS; it used to fail even at the top of a
   small stack). So code that recurses while it passes gets 4 KB of an 8 KB thread. A GC in a
   catch block, the deepest common thing to do once it fails, takes about 3.2 KB there, which
   leaves about 900 bytes.
7. **Stack traces are slow to format**: method names come from ILC's stack trace metadata,
   about 140 KB of flash in the Pico 2 sample. Its lookup used to copy the whole table into a
   sorted array of 20 bytes per method, more than the GC heap can give one object, so
   formatting an exception threw `OutOfMemoryException`. Now, when that copy would take more
   than a sixteenth of the GC heap, each lookup scans the table in place instead
   (`StackTraceMetadata.cs`), about 10 ms a frame on the Pico 2. Frames show the offset from
   the method's start, not a source line; the sample's README shows how to get one.
8. **`GetType()` has a budget**: `RuntimeType` objects made at run time (16 bytes each) go in
   a fixed frozen heap the app sets aside, `NATIVEAOT_FROZEN_HEAP_SIZE` (2 KB by default;
   `PicoFrozenHeapSize` in a `Pico2.Sdk` app). Running out ends the run with a message saying
   to raise it.
9. **Locking on a string literal faults**: the Pico 2 sample keeps string literals in flash
   (`--readonly-string-literals`), and `lock`, `Monitor.Enter` or `Monitor.Wait` on one writes
   the lock state into its object header, which the sample's flash guard turns into a fault.
   Strings built at run time live on the GC heap and can be locked. The sample's
   `App/.globalconfig` makes CA2002 a build error, which rejects a `lock` or `Monitor.Enter`
   on anything typed as `string`, though it doesn't see a literal stored as `object` or a lock
   inside a library. Making literals lockable needs CoreLib to keep their lock state in a side
   table, a change the sample's CoreLib, built from this repo, could now carry.
10. **ILC redirects data symbols to branch thunks**: ILC's ARM32 ELF writer
    (`ElfObjectWriter.EmitSymbolTable`) makes a Thumb `b.w` thunk for every undefined symbol
    and points every relocation against the symbol at the thunk, including the runtime's data
    symbols `RhpTrapThreads` and `__security_cookie`. So managed code reads the thunk's
    instruction where it means to read those variables: its `RhpTrapThreads` checks always see
    the flag set and take the slow path, and its stack cookie checks compare against a constant
    instead of the runtime's random cookie. GCC 13.3's linker accepts the thunks; GCC 15.2's,
    which Raspberry Pi's Pico extension installs for Pico SDK 2.3.0, rejects them and doesn't
    link the image (see [packaging](freertos-packaging.md#the-board-sdk-separate-repo)).

## References

- [FreeRTOS Documentation](https://www.freertos.org/Documentation/RTOS_book.html)
- [ARM AAPCS](https://github.com/ARM-software/abi-aa/blob/main/aapcs32/aapcs32.rst)
- [ARM Cortex-M Exception Handling](https://developer.arm.com/documentation/dui0552/a/the-cortex-m3-processor/exception-model)
- [NativeAOT Book of the Runtime](../botr/README.md)

## Contributing

To contribute to FreeRTOS NativeAOT support:

1. Focus on Phase 8 and the steps in the [packaging design](freertos-packaging.md)
2. Test on real ARM Cortex-M hardware or QEMU
3. Ensure bare-metal compatibility (no OS dependencies)
4. Document any FreeRTOS-specific requirements

## Contacts

For questions about FreeRTOS NativeAOT support, please file an issue on the dotnet/runtime GitHub repository with the `area-NativeAOT` and `os-freertos` labels.

---

Last Updated: 2026-12-24
Status: Phases 5, 6 and 7 Complete
