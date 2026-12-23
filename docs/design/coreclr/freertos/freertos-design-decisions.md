# FreeRTOS NativeAOT - Design Decisions and Architecture

This document records the key architectural decisions, trade-offs, and technical considerations made during the FreeRTOS NativeAOT implementation.

## Table of Contents

1. [Cross-Compilation Strategy](#cross-compilation-strategy)
2. [Type System Compatibility](#type-system-compatibility)
3. [Platform Abstraction Layer](#platform-abstraction-layer)
4. [Memory Management](#memory-management)
5. [Threading Model](#threading-model)
6. [Assembly Helper Strategy](#assembly-helper-strategy)
7. [Exception Handling](#exception-handling)
8. [Feature Exclusions](#feature-exclusions)
9. [Build System Design](#build-system-design)
10. [Future Extensibility](#future-extensibility)

## Cross-Compilation Strategy

### Decision: HOST == TARGET == FreeRTOS/ARM for the runtime

In dotnet/runtime, `HOST_*` / `CLR_CMAKE_HOST_*` describe the machine the compiled
binary **runs on**, and `TARGET_*` describe the platform it generates code for or
reads data from. The build machine has no define of its own; CMake calls it
`CMAKE_HOST_SYSTEM_*`. See the comment block above "Set HOST architecture variables"
in `eng/native/configureplatform.cmake`. HOST and TARGET differ only for cross tools
like `clrjit_universal_arm_x64`, which runs on x64 and emits ARM code.

The NativeAOT runtime runs on the device, so for this port:
- **HOST** = **TARGET** = FreeRTOS on ARM32 (`HOST_ARM`, `TARGET_ARM`, `TARGET_FREERTOS`)
- The Windows x64 build machine doesn't appear in any define

**Implementation**:
- The toolchain file uses CMake's bare-metal `Generic` system name. `configureplatform.cmake`
  maps `generic` + target OS `freertos` to host OS `freertos` and sets host arch `arm`.
- `gen-buildsys.cmd` passes `-DCLR_CMAKE_HOST_ARCH=<target arch>`, same as every other
  Windows-driven build.
- FreeRTOS-specific code checks `TARGET_FREERTOS` (equivalent to the host here). There's
  no `HOST_FREERTOS` C define.

**History**: Phases 1-4 treated HOST as the Windows build machine. The toolchain forced
`CLR_CMAKE_HOST_WIN32`/`CLR_CMAKE_HOST_ARCH_AMD64`, so device code was compiled with
`HOST_WINDOWS`, `HOST_AMD64` and `HOST_64BIT`. That compiled out the 32-bit math helpers,
picked the x64 unwind path in `UnwindSimpleHelperToCaller`, and led to workarounds:
`TARGET_WINDOWS || (HOST_WINDOWS && !TARGET_FREERTOS)` guards in minipal, `-UHOST_64BIT`
for `AsmOffsets.inc`, and `HOST_WIN32 AND NOT TARGET_FREERTOS` in CMake. These were all
reverted to upstream form when the configure was fixed in Phase 5.

### Decision: ARM GNU Toolchain (arm-none-eabi)

**Rationale**:
- Industry standard for ARM Cortex-M bare-metal development
- Well-tested newlib-nano C library
- Excellent code generation for ARM
- Wide hardware support

**Alternatives Considered**:
- **LLVM/Clang**: Modern, but less mature newlib-nano support
- **IAR EWARM**: Proprietary, licensing concerns
- **Keil MDK**: Windows-only, proprietary

**Trade-off**: GNU toolchain has slower compile times than LLVM, but better bare-metal ecosystem maturity.

## Type System Compatibility

### Decision: ARM32 Type Definitions

**Problem**: ARM32 with GCC defines types differently than Windows or Unix:
- `int32_t` = `long int` (not `int`)
- `uint32_t` = `unsigned long int` (not `unsigned int`)
- `size_t` = `unsigned int` (not `unsigned long`)

This causes template deduction failures and function overload ambiguities.

**Solution 1**: Interlocked Template Overloads

Added explicit overloads accepting `int32_t` volatile pointers with `int` arguments:

```cpp
// gcenv.interlocked.h
#if defined(TARGET_ARM) && !defined(_MSC_VER)
static int32_t CompareExchange(int32_t volatile *destination, int exchange, int comparand);
static int32_t Exchange(int32_t volatile *destination, int value);
static int32_t ExchangeAdd(int32_t volatile *addend, int value);
#endif
```

**Alternative Considered**: Could have used `static_cast<int32_t>` at all call sites, but this would require changes throughout the codebase and reduce type safety.

**Solution 2**: std::min/max Overloads

Template deduction for `std::min<T>` fails when mixing `unsigned int` and `unsigned long`:

```cpp
// gcenv.base.h - Added to std namespace to take precedence
#if defined(TARGET_ARM) && !defined(_MSC_VER)
namespace std {
    inline unsigned int min(unsigned int a, unsigned long b) { return a < b ? a : (unsigned int)b; }
    inline unsigned long min(unsigned long a, unsigned int b) { return a < b ? a : b; }
    inline unsigned int max(unsigned int a, unsigned long b) { return a > b ? a : (unsigned int)b; }
    inline unsigned long max(unsigned long a, unsigned int b) { return a > b ? a : b; }
}
#endif
```

**Why in std namespace**: Putting overloads in global namespace didn't work; `std::min` template still took precedence. Putting them in `std` namespace makes them visible during overload resolution.

**Trade-off**: Pollutes std namespace, but necessary for compatibility without extensive codebase changes.

### Decision: pthread Stubs for Bare-Metal

**Problem**: `EEThreadId` class uses `pthread_t`, `pthread_self()`, `pthread_equal()` which are not available in bare-metal newlib-nano without `_POSIX_THREADS` defined.

**Solution**: Provide minimal pthread stubs directly in `gcenv.structs.h`:

```cpp
#if defined(TARGET_FREERTOS) && !defined(_POSIX_THREADS)
typedef uint32_t pthread_t;
inline pthread_t pthread_self(void) { return 1; }
inline int pthread_equal(pthread_t t1, pthread_t t2) { return t1 == t2; }
#endif
```

**Location Choice**: Put stubs immediately before first use in `gcenv.structs.h` rather than in `pal.h` or `palrt.h`:
- Avoids redefinition errors if real pthread.h is later included
- Minimal scope - only visible where needed
- Self-contained with the class that uses it

**Alternative Considered**: Could have avoided pthread entirely and used native types, but this would require modifying `EEThreadId` class and all its usages.

**Update (Phase 7)**: `pthread_self()` returns the current task (the runtime PAL's
`GetCurrentThreadId`) now that several tasks run managed code; returning 1 made every thread
look like the owner of any held lock.

## Platform Abstraction Layer

### Decision: Separate freertos/ Directory

**Rationale**: Keep FreeRTOS-specific PAL code isolated from Windows and Unix implementations.

**Structure**:
```
src/coreclr/nativeaot/Runtime/
├── windows/          # Windows PAL
├── unix/             # Unix/Linux/macOS PAL
└── freertos/         # FreeRTOS bare-metal PAL
    ├── PalFreeRTOS.h
    ├── PalFreeRTOS.cpp
    └── NativeContext.h
```

**Alternative Considered**: Could have reused unix/ directory with conditional compilation, but this would make the code harder to understand and maintain.

### Decision: Stub Implementation for Phase 3

**Rationale**: Implement minimal stubs to get C/C++ compilation working, then fill in functionality in later phases.

**Example** - `mutex.c`:
```c
#if defined(TARGET_FREERTOS)
    // Stub for single-threaded runtime
    mtx->_impl.placeholder = 0;
    return true;
#endif
```

**Trade-off**: Runtime cannot be used yet, but allows incremental development and testing of compilation infrastructure.

**Update (Phase 7)**: `mutex.c` now uses a FreeRTOS recursive mutex from the app's glue
(`PalFreeRTOS_CreateMutex` and friends).

### Decision: System.Native imports for Console, and System.Native's own errno code

**Context**: ILC compiles the app against the linux-arm CoreLib and libraries, so `Console`
uses its Unix implementation, which calls into System.Native (25 more `SystemNative_*`
imports than a minimal app). FreeRTOS has no file system, no other file descriptors, no
terminal and no user database.

**Decision**: `SystemNativeFreeRTOS.cpp` supports only the standard streams, through newlib's
`read`/`write` (the app wires those up; the Pico SDK sends them to USB serial and UART).
`IsATty` returns 0, so `Console` treats the streams as redirected and sends no terminal
control sequences; the file, user and terminal calls fail the way they would for a missing
file or a non-terminal. The errno and `SNPrintF` imports are System.Native's own
`pal_errno.c` and `pal_string.c`, built with stand-ins for its configure-generated
`pal_config.h` and for `<netdb.h>` (`Runtime/freertos/systemnative/`), instead of a second
copy of the errno mapping.

**Trade-off**: `Console` costs about 190 KB of flash and 28 KB of RAM. Without a terminal,
typed input isn't echoed and `Console.ReadKey` throws; `Console.ReadLine` works.

### Decision: Emulate double precision VFP instructions in the fault handler

**Context**: the Cortex-M33's FPU (like the M4F's) is single precision only. ILC compiles for
linux-arm, where the FPU always has double precision, so managed code does double math with
VFP instructions on d registers, which are undefined on these cores. RyuJIT has no option to
call helpers for double math on ARM32 instead.

**Decision**: the app's fault handler passes undefined instruction faults to
`PalFreeRTOS_EmulateDoubleInstruction` (`Runtime/freertos/VfpDoubleEmulation.cpp`). It does
the instruction with the C library's soft-float routines on the task's registers (d0-d7 and
FPSCR in the exception frame, d8-d15 still in the FPU) and resumes the task after it. It
covers only the forms RyuJIT's ARM32 emitter has. The Pico 2 sample uses the SDK's default
coprocessor routines, which flush subnormals to zero; apps that need IEEE 754 subnormals can
build with `-DPICO_DEFAULT_DOUBLE_IMPL=compiler` for libgcc's, at about 15% more time per
instruction and 9 KB more RAM.

**Trade-off**: works with the stock JIT and needs nothing from the app beyond one call in its
fault handler, but every double instruction costs a fault, about 2 us on the Pico 2 (roughly
50 times slower than `float`). Teaching RyuJIT to emit soft-float calls for doubles on single
precision targets would be far faster, but needs a JIT built from this repo. The sample builds
ILC from this repo but still takes the JIT from the SDK's ILC package.

## Memory Management

### Decision: No Virtual Memory Abstraction

**Problem**: Bare-metal systems don't have virtual memory, paging, or memory protection.

**Solution**: Map `PalVirtualAlloc()` directly to heap allocation:
```cpp
void* PalVirtualAlloc_FreeRTOS(size_t size) {
    return pvPortMalloc(size);  // FreeRTOS heap allocation
}
```

**Implications**:
1. **No memory protection**: Invalid accesses cause hard faults
2. **No commit/reserve**: All memory is committed on allocation
3. **No guard pages**: Stack overflow detection uses the core's stack limit register (PSPLIM
   on ARMv8-M, which the FreeRTOS port sets per task) or FreeRTOS's context switch check
4. **Fixed heap size**: Configured at compile time in `FreeRTOSConfig.h`

**Alternative Considered**: Could have implemented a software-based virtual memory system, but this would be complex and wasteful on resource-constrained MCUs.

**Best Practice**: Users should:
- Reserve large contiguous region for GC heap at startup
- Use FreeRTOS heap_5 for multiple memory regions (external SDRAM)
- Configure `configCHECK_FOR_STACK_OVERFLOW` for overflow detection

### Decision: Disable StressLog

**Problem**: StressLog uses floating-point arithmetic and `va_list` processing not suitable for bare-metal.

**Solution**: Added `NO_STRESS_LOG` definition and comprehensive stubs in `stressLog.h`:

```cpp
#define NO_STRESS_LOG
// ... in CMakeLists.txt

// stressLog.h
#else // !STRESS_LOG
// Define log level and facility constants as dummies
#define LL_INFO10000    7
// ...
enum LogFacilitiesEnum: unsigned int {
    LF_ALWAYS = 0x80000000u,
    // ...
};
// Stub out all STRESS_LOG macros
#define STRESS_LOG0(facility, level, msg)  do { } WHILE_0
// ...
#endif
```

**Why Comprehensive Stubs**: Many files use `STRESS_LOG*` macros unconditionally, and some use log facility constants (`LF_ALWAYS`, etc.) in other contexts.

**Alternative Considered**: Could have ported StressLog to use integer-only formatting, but this would be significant effort for a debug-only feature.

**Future Enhancement**: Consider implementing lightweight bare-metal logging using UART and integer-only formatting.

## Threading Model

### Decision: Single-Threaded Runtime for Phase 3

**Rationale**:
- Simplifies initial implementation
- Allows focus on core runtime functionality
- Many embedded applications are single-threaded

**Implications**:
- No concurrent GC
- No thread synchronization primitives
- No async/await support (requires threading)
- All managed code runs on one FreeRTOS task

**Future Work (Phase 6)**:
1. Map NativeAOT `Thread` to FreeRTOS `TaskHandle_t`
2. Implement GC suspension across tasks
3. Use FreeRTOS semaphores/mutexes for synchronization
4. Map Thread Local Storage to FreeRTOS task storage

**Design Consideration**: When threading is added, must handle:
- **GC suspension**: Suspend all tasks during GC
- **Stack scanning**: Scan stacks of all tasks
- **Synchronization**: Map `Monitor`, `Mutex`, `Semaphore` to FreeRTOS primitives
- **Task scheduling**: Coordinate with FreeRTOS scheduler

**Update (Phase 7)**: items 1, 3 and 4 are done: each managed thread is a FreeRTOS task, the
runtime's locks are FreeRTOS recursive mutexes, and thread-locals live in a FreeRTOS TLS
slot. Item 2 is done too; see the next decision. The thread pool, timers and `async`/`await`
work on top of these. There's still no concurrent GC: background GC needs write watch, which
the GC only does in software on 64-bit targets, and without an MMU FreeRTOS can't provide it. See the
[status doc](freertos-nativeaot-status.md#phase-7-threading-integration---in-progress).

### Decision: GC suspension reads switched-out tasks' saved registers

**Context**: To stop a thread that's running managed code, Unix sends it a signal and
Windows suspends it and reads its context. FreeRTOS has neither.

**Solution**: A thread that's switched out has its registers on its stack, where the port's
PendSV handler saved them. `PalHijack` suspends the scheduler so it stays that way, reads those
registers, and does what Windows does after `SuspendThread`: at a GC safe point it redirects
the thread to `RhpSuspendRedirected` by changing the saved pc, and anywhere else it hijacks the
return address. With an SMP kernel the thread can be running on another core, with nothing
saved. Then the glue suspends it with `vTaskSuspend`, which has that core switch it out, waits
for the switch, and resumes it once `PalHijack` is done.

**Trade-off**: Where the registers are depends on the port. The glue handles the ARMv8-M
ports without the MPU or TrustZone, and fails the build with `#error` for anything else. Each
redirected thread keeps a 416-byte register copy. Stopping a thread on another core costs two
context switches there. `FlushProcessWriteBuffers` works the same way, switching out whatever
each other core is running, so it can delay an app's own task on that core by about as much.

**Alternative Considered**: Asking the thread to stop itself, like a signal does, by pointing
its saved pc at a stub that saves its registers and calls the runtime. That needs a hand-written
save as well as the restore, where reading the saved frame reuses the runtime's Windows path.
For a thread on another core, the RP2350 could interrupt that core with an SIO doorbell and
hijack from the interrupt, like a Unix signal handler. That only works on that chip, and the
runtime's hijack code would run in an interrupt handler, where it can't allocate the thread's
register copy (that takes `malloc`'s lock). A high priority helper task on each core could
take that core away from the thread instead, but the sample's `configRUN_MULTIPLE_PRIORITIES 0`
then keeps every lower priority task off the other cores, the GC's thread included.

### Decision: A thread's stack is at most NATIVEAOT_TASK_STACK_SIZE

**Context**: `new Thread(start, maxStackSize)` sets a maximum. A desktop OS reserves that much
address space and commits it as the stack grows, so CoreLib asks for 256 KB for the thread
pool's gate and wait threads. A FreeRTOS task needs its whole stack from `malloc` up front, and
the Pico 2 sample had about 96 KB of `malloc` heap at the time.

**Solution**: `PalFreeRTOS_CreateTask` gives a task the size it asks for up to
`NATIVEAOT_TASK_STACK_SIZE`, and that size for anything bigger (or 0).

**Trade-off**: An app thread that really needs a bigger stack can't ask for one; raising
`NATIVEAOT_TASK_STACK_SIZE` raises it for every thread.

**Alternative Considered**: Falling back to the default only when `malloc` can't give the
requested size. Then the stack a thread gets would depend on how much heap is free at the time.

### Decision: Ended threads' tasks are deleted from the timer task

**Context**: A FreeRTOS task that deletes itself (`vTaskDelete(NULL)`) gets its TCB and stack
freed by the idle task. In an app that's always busy, such as one that starts and joins
threads in a loop, the idle task never runs, and `Thread.Start` runs out of memory.

**Solution**: When a managed thread returns, its task detaches from the runtime, frees its
emulated TLS, and asks the timer task (`xTimerPendFunctionCall`) to delete it, then suspends
itself. Deleting another task frees its memory right away.

**Trade-off**: The app's `FreeRTOSConfig.h` needs timers, `INCLUDE_xTimerPendFunctionCall`
and `INCLUDE_vTaskSuspend`. If the timer task's priority is below the app's tasks, the memory
comes back when the timer task next runs, which is still sooner than the idle task.

**Alternative Considered**: Deleting ended tasks from the next `Thread.Start`. That never
frees threads that end after the last start.

## Assembly Helper Strategy

### Decision: Include-Path Shim Over File Duplication (Phase 4)

**Problem**: The 9 ARM assembly files (`WriteBarriers.S`, `AllocFast.S`, etc.) failed to compile during cross-compilation from x64 to ARM32, despite being standard GAS syntax. The failures were caused by:

1. `unixasmmacros.inc` checking `HOST_ARM` to include ARM macros. It wasn't defined because the
   configure wrongly used x64 as the host (fixed in Phase 5, see "HOST == TARGET" above).
2. `AsmOffsets.h` using `HOST_64BIT` for offset selection, which had the same root cause.
3. ASM compiler flags missing FPU support (`-mfpu=fpv4-sp-d16`)
4. GAS parsing `"QuotedString"\MacroParam` as two arguments on arm-none-eabi

**Decision**: Reuse existing assembly files unchanged via include-path shims, rather than creating 9 duplicate FreeRTOS-specific files.

**Rationale**:
- The existing assembly files use standard AAPCS calling conventions and GAS syntax — they are already bare-metal compatible
- The failures were in the build infrastructure (macros, offsets, compiler flags), not the assembly code itself
- Maintaining 9 duplicate files would create a significant maintenance burden
- Include-path shims are minimal, targeted, and easy to understand

**Implementation**:

The `freertos/` directory is listed before `unix/` in include paths. A shim file intercepts the `#include <unixasmmacros.inc>` directive:

```
Assembly file (#include <unixasmmacros.inc>)
    → finds freertos/unixasmmacros.inc (shim)
        → includes freertos/asmmacros.inc
            → defines base macros (C_FUNC, LOCAL_LABEL, etc.)
            → includes unix/unixasmmacrosarm.inc directly (the port is ARM32-only)
            → overrides INLINE_GETTHREAD (emulated TLS for bare-metal)
            → overrides GLOBAL_LABEL (handles GAS two-argument parsing)
```

**Files Created**:
- `freertos/unixasmmacros.inc` — 3-line shim redirecting to `asmmacros.inc`
- `freertos/asmmacros.inc` — FreeRTOS macro overrides (~85 lines)

**Alternative Considered**: Creating 9 separate `freertos/*.S` assembly files. Rejected because:
- Massive code duplication (~2000 lines)
- Every upstream change to the ARM assembly would need to be mirrored
- The actual assembly instructions are correct for bare-metal; only the macro infrastructure needed fixing

**Trade-off**: Include-path shims are somewhat implicit — a developer reading `WriteBarriers.S` might not realize the macros are overridden. This is documented in `asmmacros.inc` header comments and this design document.

### Superseded: AsmOffsets.inc `-UHOST_64BIT` workaround

Phase 4 added `-UHOST_64BIT` to the AsmOffsets.inc preprocessor command because
`HOST_64BIT` leaked in from the x64 build machine and produced 64-bit offsets
(`OFFSETOF__Array__m_Length` = `0x8` instead of `0x4`). With the HOST configure fixed
in Phase 5, `HOST_64BIT` is no longer defined for the device, so the workaround was
removed and the generated offsets are correct as-is.

### Decision: Emulated TLS via RhpGetThread()

**Problem**: Bare-metal has no ELF TLS support (`__tls_get_addr` requires a dynamic linker). The standard `INLINE_GETTHREAD` macro uses `INLINE_GET_TLS_VAR tls_CurrentThread` which accesses thread-local storage.

**Solution**: Override `INLINE_GETTHREAD` in `freertos/asmmacros.inc` to call `RhpGetThread()` — a C function that returns `&tls_CurrentThread`. On single-threaded bare-metal, `tls_CurrentThread` is effectively a global variable.

```asm
.purgem INLINE_GETTHREAD
.macro INLINE_GETTHREAD
    bl C_FUNC(RhpGetThread)
.endm
```

**Trade-off**: Function call overhead on every `INLINE_GETTHREAD` invocation. Acceptable for single-threaded bare-metal. It works with several tasks as is: `tls_CurrentThread` is emulated TLS, and the glue's `__emutls_get_address` keeps each task's copy in a FreeRTOS TLS slot.

### Superseded: Exclude AsmOffsetsVerify.cpp

Phases 3 and 4 left `AsmOffsetsVerify.cpp` out of the FreeRTOS build, on the theory that its
checks needed to run on the target. They don't: the file is `static_assert`s comparing the
assembly helpers' offsets (`AsmOffsets.h`) with the C++ layouts, so compiling it is the check.
With the HOST configure fixed in Phase 5 it compiles cleanly, and it's back in the FreeRTOS
build, so an offset the assembly helpers get wrong now fails the build.

## Exception Handling

### Decision: Reuse the Unix code manager and llvm-libunwind for stack walking

**Context**: GC stack scans and exception dispatch need to unwind managed frames. ILC
already emits standard ARM EHABI unwind tables (`.ARM.exidx`/`.ARM.extab`) for linux-arm.

**Decision**: Build `unix/UnixNativeCodeManager.cpp`, `unix/UnwindHelpers.cpp` and the bundled
llvm-libunwind for FreeRTOS, with libunwind in bare-metal mode (`_LIBUNWIND_IS_BAREMETAL`,
`_LIBUNWIND_HAS_NO_THREADS`). Bare-metal libunwind finds the unwind table through the
linker's `__exidx_start`/`__exidx_end` instead of the dynamic loader.

**Consequences**: no new unwinder code. The runtime is built with `-fno-exceptions` and
links the `libstdc++compat` new/delete shim, like Linux; otherwise libstdc++'s exception
support pulls in libgcc's unwinder, whose `_Unwind_*` symbols clash with libunwind's.

### Decision: 4-byte enums in the runtime (`-fno-short-enums`)

**Context**: arm-none-eabi GCC sizes enums to fit their values. ILC follows the Linux ABI,
where every enum is 4 bytes, and managed code shares enum-typed struct fields with the
runtime (EH clause kinds, for one). With 1-byte enums, managed code read three bytes of
stack garbage with every EH clause kind and skipped `finally` handlers.

**Decision**: The FreeRTOS toolchain file passes `-fno-short-enums`. The app's own C code,
the Pico SDK and newlib keep variable-size enums; no enum crosses that boundary
(`PalFreeRTOS.h` uses none), so apps link with `--no-enum-size-warning`.

### Decision: Hardware faults go through the app's fault handler

**Context**: Linux turns signals into managed exceptions in `RhpHardwareExceptionHandler`,
then redirects the signal context to `RhpThrowHwEx`. On Cortex-M the vector table, and so
the HardFault handler, belongs to the app (the Pico SDK owns it in the sample).

**Decision**: The runtime exports `PalFreeRTOS_HandleFault(frame, faultAddress)`. The app's
HardFault handler calls it with the exception frame the core stacked; it runs the same
`RhpHardwareExceptionHandler` as Linux and, for a fault in managed code, rewrites the
stacked PC, R0, R1 and xPSR so the exception return lands in `RhpThrowHwEx`.

**Making null dereferences fault is the app's job**, because it depends on the chip. ILC
relies on a fault for field offsets under 2 KB. On the RP2350 address 0 is the bootrom,
which is readable, and the ARMv8-M MPU can't block privileged reads. The Pico 2 sample
locks both cores out of the bootrom through `ACCESSCTRL` instead (`rom_guard.c`), each core
only changing its own bit:

- Native code in a task opens it around bootrom calls with interrupts off; the SDK's flash
  and BOOTSEL reboot functions and TinyUSB's task are wrapped to do that.
- Interrupt handlers get it opened on demand by the fault handler, and a wrapper around
  FreeRTOS's PendSV handler locks it again before the core returns to a task.
- Managed code only runs in tasks, so it never runs with the bootrom open.

**Alternative considered**: explicit null checks from the compiler. Portable, but it costs
code size and speed, needs ILC built from this repo, and still needs a JIT change because
accesses at offset 0 rely on a fault even with no unchecked offset allowed.

See the [Phase 5 plan](freertos-phase5-plan.md), Step 7, for the details and test results.

## Feature Exclusions

### Decision: Exclude Debug-PAL, Unwinder, Interop

**Rationale**: These components have hard dependencies on Windows or POSIX that aren't applicable to bare-metal:

```cmake
# src/coreclr/CMakeLists.txt
if(NOT CLR_CMAKE_TARGET_FREERTOS)
  if(CLR_CMAKE_TARGET_WIN32 OR CLR_CMAKE_TARGET_UNIX)
    add_subdirectory(debug/debug-pal)
  endif()
  add_subdirectory(unwinder)  # Requires DWARF/SEH unwinding
  add_subdirectory(interop)   # Requires COM, WinRT
endif()
```

**Implications**:
- **debug-pal**: Debugging via hardware debugger (OpenOCD, J-Link) instead
- **unwinder**: CoreCLR's VM/DAC unwinder; NativeAOT walks stacks with llvm-libunwind instead (see Exception Handling)
- **interop**: No COM/WinRT on bare-metal (not needed)

**Alternative**: Could have stubbed these out, but complete exclusion is cleaner and reduces binary size.

### Decision: Exclude DebugHeader.cpp

**Problem**: `DebugHeader.cpp` directly uses `StressLogChunk` and `StressMsg` types which don't exist when `NO_STRESS_LOG` is defined.

**Solution**: Conditional exclusion:
```cmake
if(CLR_CMAKE_TARGET_FREERTOS)
    list(REMOVE_ITEM COMMON_RUNTIME_SOURCES DebugHeader.cpp)
endif()
```

**Trade-off**: Loses some debug information embedding, but this is primarily for development debugging which can use hardware debugger instead.

## Build System Design

### Decision: CMake-based Build System

**Rationale**:
- Consistent with existing dotnet/runtime build system
- Good cross-compilation support
- IDE integration (VS Code, CLion)

**Key CMake Variables**:
```cmake
CLR_CMAKE_TARGET_FREERTOS=1    # Enable FreeRTOS target
TARGET_FREERTOS=1              # Preprocessor define
FEATURE_NATIVEAOT_FREERTOS=1   # Feature flag
NO_STRESS_LOG=1                # Disable StressLog
```

**Toolchain File Pattern**:
```cmake
# arm-none-eabi-gcc.cmake
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_CXX_COMPILER arm-none-eabi-g++)
```

**Alternative Considered**: Makefile-based system would be simpler but less portable and harder to integrate with IDEs.

### Decision: Separate Build Configuration

**Structure**:
```
artifacts/
├── obj/coreclr/
│   ├── windows.x64.Debug/     # Windows builds
│   ├── linux.x64.Debug/       # Linux builds
│   └── freertos.arm.Debug/    # FreeRTOS builds
└── bin/coreclr/
    └── freertos.arm.Debug/
        └── nativeaot/Runtime/Full/
            ├── libRuntime.WorkstationGC.a
            └── libRuntime.ServerGC.a
```

**Rationale**: Separate directories prevent cross-contamination between host and target builds.

## Future Extensibility

### Multi-Architecture Support

**Current**: ARM32 (Cortex-M) only

**Future Targets**:
- **ARM64** (Cortex-A for larger FreeRTOS systems)
- **RISC-V** (growing embedded market)
- **Xtensa** (ESP32 chips)

**Design**: Architecture-specific code in subdirectories:
```
freertos/
├── arm/          # ARM32 Cortex-M
├── arm64/        # ARM64 Cortex-A
├── riscv/        # RISC-V
└── common/       # Shared code
```

### RTOS Portability

**Current**: FreeRTOS-specific

**Potential Future RTOSes**:
- **Zephyr** - Linux Foundation RTOS
- **Azure RTOS** (ThreadX) - Microsoft RTOS
- **QNX Neutrino** - Real-time UNIX
- **VxWorks** - Industrial RTOS

**Design Consideration**: Could create generic "RTOS PAL" abstraction:
```
Runtime/
├── rtos/             # Generic RTOS abstraction
│   └── freertos/     # FreeRTOS implementation
│   └── zephyr/       # Zephyr implementation
│   └── threadx/      # ThreadX implementation
```

**Trade-off**: Abstraction adds complexity; only create when second RTOS is supported.

### Memory Model Options

**Current**: Single heap, no memory protection

**Future Options**:
1. **MPU Support**: Use ARM Cortex-M MPU for memory protection
2. **External SDRAM**: Large heap in external memory
3. **Hybrid Model**: Critical data in internal SRAM, bulk data in external SDRAM
4. **Multi-Heap**: Separate heaps for different purposes

**Implementation**: Configure via `FreeRTOSConfig.h` and linker script.

## Lessons Learned

### 1. HOST means "where it runs", not "where it's built"

Phases 1-4 assumed `HOST_*` described the build machine, so the device was compiled as
Windows x64. Each symptom got a local workaround, while the real fix was one line of
configure logic. When cross-compiling, check what `HOST_*` actually expands to in
`build.ninja` before patching individual `#if`s. Leave upstream `HOST_WINDOWS` checks
alone, and add FreeRTOS branches next to them:

```cpp
#ifdef HOST_WINDOWS
    // Windows-specific code
#elif defined(TARGET_FREERTOS)
    // FreeRTOS-specific code
#else
    // Unix/POSIX code
#endif
```

### 2. ARM32 Type System Requires Care

Template metaprogramming fails with ARM32 type definitions. Always test with ARM GCC, not just MSVC or Clang.

### 3. Incremental Implementation Works Well

Phased approach (build system → types → PAL → assembly → exceptions → threading) allowed:
- Early validation of approach
- Parallel work on different phases
- Clear progress milestones

### 4. Comprehensive Stubs Essential

Stubbing out unavailable features with proper signatures and constants (e.g., StressLog) prevents cascade of compilation errors.

### 5. Reuse Over Duplication

Phase 4 demonstrated that fixing the build infrastructure (macros, offsets, compiler flags) was far superior to duplicating source files. The include-path shim approach added ~90 lines of code while avoiding ~2000 lines of duplicated assembly. This principle should guide future phases.

### 6. CMAKE_FLAGS_INIT Only Applies at Initial Configuration

`CMAKE_ASM_FLAGS_INIT` (and similar `_INIT` variables) only take effect during the first `cmake` configuration. Subsequent reconfigures read from the CMake cache. When changing toolchain files, either delete `CMakeCache.txt` or update the cache manually.

### 7. GAS Macro Parsing Varies Across Toolchains

GNU Assembler (GAS) behavior for macro argument parsing differs between native ARM builds and arm-none-eabi cross-compilation. Quoted strings concatenated with macro parameter expansions (`"string"\param`) may be split into separate arguments. Design macros defensively with optional extra parameters.

## References

### ARM Architecture
- [ARM Architecture Reference Manual](https://developer.arm.com/documentation/ddi0406/latest/)
- [AAPCS - Procedure Call Standard](https://github.com/ARM-software/abi-aa/blob/main/aapcs32/aapcs32.rst)
- [Cortex-M Programming Guide](https://developer.arm.com/documentation/den0042/latest/)

### FreeRTOS
- [FreeRTOS Developer Documentation](https://www.freertos.org/Documentation/)
- [FreeRTOS API Reference](https://www.freertos.org/a00106.html)
- [FreeRTOS Memory Management](https://www.freertos.org/a00111.html)

### NativeAOT
- [NativeAOT Overview](https://github.com/dotnet/runtime/blob/main/docs/design/coreclr/botr/README.md)
- [Runtime Architecture](https://github.com/dotnet/runtime/tree/main/docs/design/coreclr/botr)
- [GC Design](https://github.com/dotnet/runtime/blob/main/docs/design/coreclr/botr/garbage-collection.md)

### Build Systems
- [CMake Documentation](https://cmake.org/documentation/)
- [CMake Cross Compiling](https://cmake.org/cmake/help/latest/manual/cmake-toolchains.7.html)

---

Last Updated: 2026-12-15
Document Version: 1.2 (Phase 7 in progress)
Authors: NativeAOT FreeRTOS Team
