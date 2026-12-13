# FreeRTOS Platform Abstraction Layer (PAL)

This directory contains the Platform Abstraction Layer (PAL) implementation for FreeRTOS bare-metal RTOS support in NativeAOT.

## Overview

The FreeRTOS PAL provides the bridge between the NativeAOT runtime and FreeRTOS APIs, enabling managed .NET code to run on ARM Cortex-M microcontrollers in bare-metal environments.

## Files

### PalFreeRTOS.h
The FreeRTOS glue interface: plain C functions for tasks, events, mutexes, critical sections,
ticks and the GC heap. The runtime library calls these instead of including FreeRTOS headers,
because `FreeRTOSConfig.h` belongs to the app.

### PalFreeRTOSGlue.c
Implements `PalFreeRTOS.h` on FreeRTOS. **Not part of the runtime library**: the app compiles
it next to its own `FreeRTOSConfig.h`. It also provides a per-task `__emutls_get_address` and
the 64-bit `__sync_*_8` atomics ARMv8-M lacks. Build options (`NATIVEAOT_GC_HEAP_SIZE`,
`NATIVEAOT_GC_HEAP_SECTION`, ...) are listed at the top of the file.

### PalFreeRTOS.cpp
The runtime PAL (`Pal*` functions from `Pal.h`) on top of the glue. Single core; no return
address hijacking and no module bounds yet. Also `PalFreeRTOS_HandleFault`, which the app's
HardFault handler calls to turn faults in managed code (null dereferences) into managed
exceptions. The app has to make reads near address 0 fault first; the Pico 2 sample's
`rom_guard.c` and `fault_handler.c` show how on the RP2350.

### SystemNativeFreeRTOS.cpp
The `SystemNative_*` imports ILC's linux-arm CoreLib needs: malloc, anonymous mmap, time,
errno and `LowLevelMonitor`.

### Stack walking (no file here)
FreeRTOS reuses `unix/UnixNativeCodeManager.cpp` and `unix/UnwindHelpers.cpp` with the bundled
llvm-libunwind built for bare metal (`_LIBUNWIND_IS_BAREMETAL`). ILC emits ARM EHABI unwind
tables, and libunwind finds them through the linker's `__exidx_start`/`__exidx_end`.

The GC side lives in `src/coreclr/gc/freertos/gcenv.freertos.cpp`.

### asmmacros.inc (Phase 4)
FreeRTOS-specific assembly macro overrides for cross-compilation.

**Purpose**: Fixes assembly macro includes that fail during x64→ARM32 cross-compilation:
- Force-includes ARM macros (bypassing `HOST_ARM` check in `unixasmmacros.inc`)
- Overrides `INLINE_GETTHREAD` for emulated TLS (bare-metal has no ELF TLS)
- Overrides `GLOBAL_LABEL` to handle GAS quoted-string argument parsing
- Overrides `INLINE_GET_TLS_VAR` and `INLINE_GET_ALLOC_CONTEXT_BASE`

**Key Design**: Uses `.purgem`/`.macro` pattern to override macros defined in `unixasmmacrosarm.inc`.

### unixasmmacros.inc (Phase 4)
Include-path shim that redirects `#include <unixasmmacros.inc>` to `asmmacros.inc`.

**How It Works**: The `freertos/` directory is listed before `unix/` in include paths. When assembly files do `#include <unixasmmacros.inc>`, this shim is found first and redirects to the FreeRTOS-specific `asmmacros.inc` instead of the unix version.

### NativeContext.h
`NATIVE_CONTEXT` for Cortex-M. `EHHelpers.cpp` includes `NativeContext.h` on every platform, so
it has to exist, but FreeRTOS doesn't use it any more: hardware faults go through
`PAL_LIMITED_CONTEXT` (see `PalFreeRTOS_HandleFault`).

## Architecture Support

Tested on the Raspberry Pi Pico 2 (RP2350, Cortex-M33, ARMv8-M Mainline, single precision
FPU) with the Pico SDK. The runtime is built with the toolchain file
`eng/common/cross/toolchain.freertos-windows.cmake` (`-mcpu=cortex-m33`, hard-float ABI,
`-fno-short-enums`). ILC's Thumb-2 output rules out ARMv6-M parts such as the RP2040.

## Integration with FreeRTOS

All FreeRTOS calls go through `PalFreeRTOSGlue.c`, which the app compiles against its own
`FreeRTOSConfig.h`. The runtime library itself includes no FreeRTOS headers.

### Memory

- **GC heap**: a fixed block the app sets aside (`NATIVEAOT_GC_HEAP_SIZE`, optionally placed
  with `NATIVEAOT_GC_HEAP_SECTION`, e.g. in PSRAM). `gc/freertos/gcenv.freertos.cpp` hands it
  out to the GC, and the GC sizes its segments from it. By the Phase 5 plan's math, about
  128 KB is the smallest heap that fits (untested; the sample uses 256 KB).
- **Everything else** (runtime data structures, `PalVirtualAlloc`, task stacks) comes from
  `malloc`. The sample uses FreeRTOS heap_3 so FreeRTOS and the runtime share newlib's heap.
  `PalVirtualAlloc` returns page-aligned, zeroed memory like `VirtualAlloc`.

### Threads

- Managed `Main` runs in whatever task the app calls the bootstrapper from. The runtime
  starts the finalizer (and, if enabled, the background GC) as FreeRTOS tasks of
  `NATIVEAOT_TASK_STACK_SIZE` bytes.
- Thread-local storage is GCC's emulated TLS. The glue provides a per-task
  `__emutls_get_address` in FreeRTOS TLS slot `NATIVEAOT_TLS_INDEX`; libgcc's and the Pico
  SDK's versions are per program or per core.
- Single core only (`PalGetProcessCpuCount` returns 1). No return address hijacking yet, so GC
  suspension relies on threads reaching a GC poll.

### Synchronization

| Runtime primitive | FreeRTOS primitive |
|-------------------|--------------------|
| Event (manual and auto reset) | Event group |
| Mutex, `LowLevelMonitor` | Recursive mutex (plus an auto-reset event for `LowLevelMonitor`) |
| Critical section, 64-bit atomics | `taskENTER_CRITICAL` (skipped before the scheduler starts) |

### Time

Milliseconds from the FreeRTOS tick count (`xTaskGetTickCount`, extended to 64 bits).
`PalSleep` is `vTaskDelay`. `Stopwatch` reports nanoseconds at tick resolution.

## Hardware Exceptions

The app owns the vector table. Its HardFault handler calls `PalFreeRTOS_HandleFault` with the
exception frame the core stacked and the faulting data address. For a fault in managed code
(or in a write barrier or interface dispatch helper), that runs the same
`RhpHardwareExceptionHandler` as Linux and rewrites the stacked PC, R0, R1 and xPSR so the
exception return lands in `RhpThrowHwEx`, which raises the managed exception. Faults below
4 KB become `NullReferenceException`.

Null dereferences only fault if something makes low addresses fault, and that depends on the
chip. On the RP2350 address 0 is the readable bootrom; the Pico 2 sample locks core 0 out of
it (`rom_guard.c`, `fault_handler.c` in `src/coreclr/nativeaot/freertos/pico2-hello/`).

Not handled yet: stack overflow, and faults other than precise data faults (they go to the
app's crash handler).

## Assembly Helper Status

**Status**: ✅ All 9 assembly files compile and link (Phase 4 complete)

The existing ARM assembly files (`arm/*.S` and `runtime/arm/*.S`) are reused unchanged. Cross-compilation issues are fixed via include-path shims in this directory (`asmmacros.inc`, `unixasmmacros.inc`). See the [Phase 4 Completion Report](../../../../docs/design/coreclr/freertos/freertos-phase4-plan.md) for details.

**Assembly Files (all compiling)**:
1. WriteBarriers.S - GC write barriers and card table updates
2. AllocFast.S - Fast path object/array allocation
3. StubDispatch.S - Interface dispatch stubs
4. GcProbe.S - GC suspension points
5. PInvoke.S - Managed-to-native transitions
6. ExceptionHandling.S - Exception dispatch and funclet calls
7. UniversalTransition.S - Universal transition thunks
8. MiscStubs.S - Stack probing
9. InteropThunksHelpers.S - Interop common stub

## Testing

The Pico 2 sample (`src/coreclr/nativeaot/freertos/pico2-hello/`, see its README) is the
end-to-end test. Its C# app checks GC, exceptions and null references and returns 42 when they
all pass. Its crash log saves everything printed to flash, so a run can be checked without a
debug probe.

## Debugging

- **Output**: the sample routes `printf` to USB CDC and UART0 through the Pico SDK's stdio.
  Runtime fatal errors (`PalPrintFatalError`) go to stderr, so they end up there too.
- **Crash log**: on exit, abort or an unrecoverable HardFault the sample writes its output to
  the last flash sector and reboots into BOOTSEL; read it with
  `picotool save -r 0x103ff000 0x10400000 crash_log.bin`.
- **Debug probe**: OpenOCD with `-f interface/cmsis-dap.cfg -f target/rp2350.cfg`, then
  `arm-none-eabi-gdb pico2_hello.elf` and `target remote localhost:3333`.

## Configuration

### FreeRTOSConfig.h requirements

`PalFreeRTOSGlue.c` checks these with `#error`:

- `configNUM_THREAD_LOCAL_STORAGE_POINTERS` greater than `NATIVEAOT_TLS_INDEX` (default 0)
- `configRECORD_STACK_HIGH_ADDRESS 1` and `configUSE_TRACE_FACILITY 1` (task stack bounds)
- `configUSE_RECURSIVE_MUTEXES 1` and event groups

On the RP2350 port, also set `configSUPPORT_STATIC_ALLOCATION 1` (with
`configKERNEL_PROVIDED_STATIC_MEMORY 1`); otherwise the port's pre-main allocation leaves
interrupts masked until the scheduler starts. The sample's `FreeRTOSConfig.h` is a working
starting point.

### Glue build options

`NATIVEAOT_GC_HEAP_SIZE`, `NATIVEAOT_GC_HEAP_SECTION`, `NATIVEAOT_TASK_STACK_SIZE` and
`NATIVEAOT_TLS_INDEX`, described at the top of `PalFreeRTOSGlue.c`.

## Contributing

What's left, roughly in order:

1. **Phase 6 (hardware exceptions)**: stack overflow, faults other than null dereferences
2. **Phase 7 (threading)**: several managed tasks, return address hijacking for GC suspension,
   multi-core
3. **ILC**: a real FreeRTOS target instead of compiling for linux-arm and patching the object

## References

- [FreeRTOS API Reference](https://www.freertos.org/a00106.html)
- [ARM Cortex-M Programming Guide](https://developer.arm.com/documentation/den0042/latest/)
- [AAPCS - ARM Procedure Call Standard](https://github.com/ARM-software/abi-aa/blob/main/aapcs32/aapcs32.rst)
- [FreeRTOS NativeAOT Status](../../../../docs/design/coreclr/freertos/freertos-nativeaot-status.md)

---

Last Updated: 2026-12-13
