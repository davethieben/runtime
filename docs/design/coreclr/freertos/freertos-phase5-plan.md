# Phase 5: End-to-End Linking and Minimal Execution - Plan

## Objective

Link the NativeAOT runtime static libraries with a minimal FreeRTOS application and achieve first managed code execution on ARM Cortex-M bare-metal (or QEMU emulation).

## Prerequisites

- Phase 4 complete ✅ (all runtime libraries compile and link)
- ARM GNU Toolchain 13.3.1+ installed
- QEMU ARM system emulator (for testing without hardware)
- .NET SDK with NativeAOT ILC

## Scope

Phase 5 bridges the gap between "runtime libraries compile" and "managed code runs". This involves:

1. Getting NativeAOT ILC to produce an ARM32 bare-metal object file from C#
2. Creating the linker script and startup code for a FreeRTOS target
3. Linking everything together into a bootable ELF
4. Running it on QEMU or real hardware

## Architecture

```
┌─────────────────────────────────────────────────────┐
│                  Final ELF Binary                    │
├─────────────────────────────────────────────────────┤
│  startup.o          Vector table, reset handler      │
│  main.o             FreeRTOS init, managed entry     │
│  FreeRTOS/*.o       FreeRTOS kernel                  │
│  managed_app.o      ILC-compiled C# code             │
│  libRuntime.WorkstationGC.a  NativeAOT runtime       │
│  libBootstrapper.a           NativeAOT bootstrapper   │
│  libc.a (newlib-nano)        C library               │
├─────────────────────────────────────────────────────┤
│  link.ld            Memory layout (flash, SRAM)      │
└─────────────────────────────────────────────────────┘
```

## Step 1: Investigate ILC ARM32 Bare-Metal Output

### Questions to Answer

- [x] Can ILC target ARM32 with no OS (`TargetOS=none` or `TargetOS=freertos`)?
- [x] What object format does ILC produce? (ELF `.o`, static library?)
- [x] What external symbols does ILC-generated code reference?
- [x] What entry point convention does ILC use? (`__managed__Main`? `StartupCodeMain`?)
- [ ] Does ILC need a custom System.Private.CoreLib for bare-metal? (partly answered, see below)

### Findings (2026-11-29)

Probe: a `static int Main() => 42` app published with SDK 10.0.115 for `linux-arm`
with `PublishAot=true` and `DisableUnsupportedError=true`. ILC runs fine on Windows
and writes `obj/.../native/App.o`; only the final Linux link fails, which we don't need.
The branch has no ILC changes, so the stock 10.0 ILC package is representative.

**Target OS.** ILC's `TargetOS` enum has no FreeRTOS or bare-metal value. Use
`--targetos:linux --targetarch:arm`. Nothing in the output is Linux-specific at the
object level (no syscalls, no CP15 TLS reads); the OS shows up only as imported symbols.

**Object format.** A single relocatable ELF32 ARM object, EABI v5, hard-float
(`Tag_ABI_VFP_args: VFP registers`). It's about 1 MB for the trivial app with full CoreLib.
Managed code lives in `__managedcode`, plus `__unbox`, `__modules`, `.hydrated` (NOBITS,
filled at startup by `--dehydrate`), and `.ARM.exidx/.ARM.extab__managedcode`. ILC emits
no `$a`/`$t` mapping symbols, so disassemble with `objdump -M force-thumb`.

**Instruction set.** All Thumb-2: no ARM-mode code, no NEON, no `d16`-`d31`, and no
hardware divide (it calls helpers instead). It does emit about 25 double-precision VFP
instructions (`vcvt.f64`, `vcmp.f64`, `vdiv.f64`, ...) in a few CoreLib methods
(`HashHelpers.IsPrime`, `Array.CopyImplPrimitiveWiden`, `ProcessorIdCache`,
`GetMemoryPressure`). The target board is the **Raspberry Pi Pico 2 (RP2350,
Cortex-M33)**, whose FPU is single-precision only (FPv5-SP-D16), so those instructions
fault with a UsageFault. We need either a fault handler that emulates them, or a JIT
change that routes double math through helpers. (The original Pico, RP2040/Cortex-M0+,
can't run this code at all: it's ARMv6-M and has no Thumb-2.) The ELF attribute
`Tag_CPU_name: arm7tdmi` is just ILC's generic default and doesn't describe the real ISA.

**Entry point.** ILC defines `__managed__Main` and `App__Module___StartupCodeMain`.
The exe bootstrapper (`nativeaot/Bootstrap/base`, built as a loose `main.cpp.obj`,
not an archive) defines `main` and calls `RhInitialize` -> `InitializeModules` ->
`__managed__Main`. It also needs the linker-generated `__start_/__stop_` symbols for
`__managedcode`, `__modules` and `__unbox`, so the Step 3 linker script must keep those
sections as named output sections (and `KEEP` them) or define the symbols by hand.

**Undefined symbols.** App.o imports 121 symbols. Against the Debug FreeRTOS runtime
(`libRuntime.WorkstationGC.a`, `libaotminipal.a`, bootstrapper), 39 were unresolved at
first. After the HOST fix below, 27 remain:

| Group | Symbols | Fix |
|---|---|---|
| libc / libgcc | `memmove`, `memset`, `__aeabi_unwind_cpp_pr0/pr1` | newlib + libgcc, free |
| ~~32-bit math helpers~~ | `Div/Mod{Int32,UInt32,UInt64}Internal`, `RhpLMul`, `RhpLRsz`, `RhpLng2Dbl/Flt`, `RhpULng2Dbl/Flt` | resolved by the HOST fix |
| `__security_cookie` | 1 | defined in `startup.cpp` only under `TARGET_UNIX` |
| `RhCreateCrashDumpIfEnabled` | 1 | defined only under `TARGET_UNIX`; needs a FreeRTOS no-op |
| `SystemNative_*` | 21: malloc/free, mmap/mprotect/munmap, `LowLevelMonitor_*`, timestamps, errno, getenv, random bytes, abort, log, sched_getcpu | needs a FreeRTOS `System.Native` shim (the biggest real work item) |

**CoreLib.** The stock linux-arm CoreLib works as ILC input. Its size (about 220 KB
of code for a trivial app) fits a 1 MB flash part but leaves little room. Trimming is
a later concern, not a blocker.

### Fixed: HOST_* defines were the build machine's, not the device's

**Problem.** The toolchain file forced `CLR_CMAKE_HOST_WIN32`/`CLR_CMAKE_HOST_ARCH_AMD64`
and `gen-buildsys.cmd` passed `-DCLR_CMAKE_HOST_ARCH=x64`, so device code compiled with
`-DHOST_WINDOWS -DHOST_AMD64 -DHOST_64BIT`. `HOST_*` means the machine the binary runs
on, which is the device here. Symptoms: the 32-bit math helpers were compiled out, x86
`__cpuid` code built into minipal, `gc.cpp` had 64-bit constant overflow warnings,
`UnwindSimpleHelperToCaller` used the x64 "pop return address" path instead of reading
`LR`, and about 145 `HOST_64BIT` checks in the runtime and GC got the wrong value.

**Fix (2026-11-29).**
- `configureplatform.cmake` maps CMake's `Generic` + target `freertos` to host OS
  `freertos` and host arch `arm`.
- Removed the forced host values from the toolchain file and `gen-buildsys.cmd`.
- Reverted the workarounds to upstream form: minipal `HOST_WINDOWS` guards,
  `HOST_WIN32 AND NOT TARGET_FREERTOS` in CMake, `-UHOST_64BIT` for `AsmOffsets.inc`,
  and `HOST_64BIT` in `CachedInterfaceDispatch.cpp`.
- Code that used to get Windows types via `HOST_WINDOWS` now includes the PAL shim
  explicitly for FreeRTOS (`CommonTypes.h`, `Pal.h`).
- Event tracing is off for FreeRTOS in the NativeAOT runtime, which matches
  `clrfeatures.cmake`. The old build only compiled against a stale generated header.
- Added a 32-bit `BitScanReverse` in `palrt.h`, `NATIVE_CONTEXT::GetLr()`, and an
  explicit "no hardware exception handler yet (Phase 6)" branch in `startup.cpp`.

**Result.** The libraries build cleanly with `HOST_ARM` and no `HOST_64BIT`. The 12 math
helpers now resolve, the implicit-declaration and overflow warnings are gone, and
`AsmOffsets.inc` gives 32-bit offsets without any workaround.

**Building.** `build.cmd` needs VS 2022 (`build-runtime.cmd` checks for it) and this
machine has VS 18, so configure directly with CMake:

```bash
cmake -G Ninja -S src/coreclr -B artifacts/obj/coreclr/freertos.arm.Debug \
  -DCLR_CMAKE_HOST_ARCH=arm -DCLR_CMAKE_TARGET_OS=freertos -DCLR_CMAKE_TARGET_ARCH=arm \
  "-DCMAKE_TOOLCHAIN_FILE=$PWD/eng/common/cross/toolchain.freertos-windows.cmake" \
  -DCMAKE_BUILD_TYPE=Debug -DCLI_CMAKE_FALLBACK_OS=freertos \
  -DCLR_CMAKE_PGO_INSTRUMENT=0 -DCLR_CMAKE_PGO_OPTIMIZE=0 -DCLR_DOTNET_RID=freertos-arm
cmake --build artifacts/obj/coreclr/freertos.arm.Debug --target nativeaot/all
```

(The toolchain path was relative here at first; it has to be absolute, since CMake looks for a
relative one in the build and source folders.)

### Target board: Raspberry Pi Pico 2 (RP2350)

The toolchain now targets the Cortex-M33 with the Pico SDK's CPU flags plus hard-float
(`-mcpu=cortex-m33 -mthumb -march=armv8-m.main+fp+dsp -mfloat-abi=hard`). ILC passes
floats in VFP registers, so the Pico SDK and FreeRTOS side must be built with
`PICO_HARD_FLOAT_ABI=1`. The Pico SDK (`%PICO_SDK_PATH%`, 2.3.0) supplies boot/startup
code, linker scripts, clocks and stdio, and the FreeRTOS RP2350 port builds on it.
Steps 3-5 below are built on the Pico SDK.

### Investigation Steps

1. Study ILC source code for target OS handling
2. Try compiling a minimal C# program with ILC for Linux ARM32
3. Examine the symbol table of the resulting object
4. Identify all undefined symbols that must be resolved by the runtime libraries

## Step 2: Create Minimal C# Test Application

```csharp
// Program.cs - Absolute minimum managed code
static class Program
{
    static int Main()
    {
        // Phase 5 goal: reach this point and return
        return 42;
    }
}
```

This is `src/coreclr/nativeaot/freertos/pico2-hello/App/`. It's a normal `PublishAot`
project for `linux-arm`, with empty `Directory.Build.props`/`.targets` so the repo's build
settings stay out. Compile it with NativeAOT ILC:

```bash
dotnet msbuild -restore -t:IlcObject -p:RuntimeIdentifier=linux-arm -p:Configuration=Release -p:_IsPublishing=true
```

`IlcObject` stops once ILC writes `obj/Release/net10.0/linux-arm/native/App.o`. Plain
`dotnet publish` gets the same `App.o` but then fails trying to link a Linux executable.
`_IsPublishing` is what `dotnet publish` sets; without it the SDK doesn't resolve the ILC
package.

## Steps 3-5: Pico 2 App (Pico SDK + FreeRTOS)

The hand-written linker script, startup code and `main.c` from the original plan are
replaced by the Pico SDK, which already provides the boot block, vector table, crt0, linker
script, clocks and stdio. The app lives in `src/coreclr/nativeaot/freertos/pico2-hello/`; its
[README](../../../../src/coreclr/nativeaot/freertos/pico2-hello/README.md) covers
prerequisites, building, flashing, the crash log and the bootrom rules for native code.

| File | What it does |
|------|--------------|
| `CMakeLists.txt` | Standalone Pico SDK project (`pico2`, `rp2350-arm-s`, `PICO_HARD_FLOAT_ABI=1`), links the ILC object, the bootstrapper and the runtime libraries |
| `main.cpp` | `stdio_init_all()`, then runs the bootstrapper's `main` in a FreeRTOS task with a 16 KB stack and calls `exit()` with its result |
| `app_gpio.c` | C wrappers for the SDK's inline GPIO functions, which the C# app calls through P/Invoke |
| `crash_log.c` | Copies all output into a RAM ring and saves it to the last flash sector on exit or an unrecoverable fault, then reboots into BOOTSEL (see Step 7) |
| `fault_handler.c` | HardFault handler: passes managed faults to the runtime as `NullReferenceException` and hands the rest to the crash log (see Step 7) |
| `rom_guard.h`, `rom_guard.c` | Locks each core out of the bootrom so null dereferences fault. Native code in tasks opens it with `rom_guard_begin`/`rom_guard_end` (the SDK's flash and reboot functions and TinyUSB's task are wrapped to do that); interrupt handlers get it opened on demand and locked again in PendSV (see Step 7) |
| `FreeRTOSConfig.h` | The SMP kernel on both cores (since 2026-12-22; single core before), with the app's tasks free to run on either one (since 2026-12-23), heap_3 (newlib malloc, one heap shared with the runtime), static allocation on (see Step 7), the settings the RP2350_ARM_NTZ port requires |
| `cpu_attributes.c` | Empty file; its `.ARM.attributes` section gets copied into the ILC object |
| `App/` | The C# app (prints a line per check, `Main` returns 42). Its `IlcObject` target runs publish only as far as ILC, so it writes `App.o` without trying to link a Linux executable |
| `PalFreeRTOSGlue.c` (from `nativeaot/Runtime/freertos/`) | FreeRTOS glue compiled against this app's config; the app sets `NATIVEAOT_GC_HEAP_SIZE` to 224 KB |

FreeRTOS comes from Raspberry Pi's fork (`https://github.com/raspberrypi/FreeRTOS-Kernel`).
The upstream kernel only has the RP2040 port; the fork adds `RP2350_ARM_NTZ`. Point
`FREERTOS_KERNEL_PATH` at it.

Two link fixes the app handles:

- **ILC object attributes.** ILC tags its object as `arm7tdmi` (ARMv4T), and ld refuses to
  merge that with ARMv8-M. The CMake project swaps in the attributes of an object built with
  the M33 flags (`objcopy --update-section`). Removing the section doesn't work because ILC's
  debug info has relocations against the section symbol.
- **Bootstrapper `main`.** The Pico SDK's crt0 calls `main`, so the bootstrapper's `main` is
  renamed with `-Dmain=nativeaot_main`. The rename drops `main`'s implicit C linkage, so the
  caller has to be C++ too.

Build it (needs the dotnet CLI on PATH; the build runs ILC on `App/` when its sources change):

```bash
cmake -G Ninja -S src/coreclr/nativeaot/freertos/pico2-hello -B <build dir>
ninja -C <build dir>
```

To link some other ILC output instead of `App/`, pass `-DMANAGED_OBJECT=<path to .o>`.

## Step 6: Link Everything

Status (2026-11-29): **links**. `pico2_hello.elf`/`.uf2` builds with no undefined symbols.
With the current sample app (GC, exception, null reference and double checks plus `Console`
output and input), about 1.4 MB of the 4 MB flash and 411 KB of static RAM (256 KB of it is
the GC heap and 88 KB is ILC's rehydrated data), which leaves about 101 KB of heap for
FreeRTOS tasks and runtime `malloc`. `Console` output alone added about 190 KB of flash and
25 KB of RAM; `Console.ReadLine` added about 3 KB more RAM; doubles (the check and the
emulation) added about 40 KB of flash. Building with `-DPICO_DEFAULT_DOUBLE_IMPL=compiler`
costs 8 KB more RAM, since the SDK runs libgcc's soft-float from RAM. Turning off stack trace
metadata (see "Unhandled exceptions" in Step 7) took flash down to about 1.3 MB.

The first full link was missing 85 symbols. That count covered what the runtime libraries
import, not just App.o (the earlier "27 missing" only looked at App.o). They were filled in
like this:

| Group | Where it lives now |
|-------|--------------------|
| `GCToOSInterface::*`, `GCEvent::*` (32) | `gc/freertos/gcenv.freertos.cpp` |
| `Pal*` (22), `RhFailFast` | `nativeaot/Runtime/freertos/PalFreeRTOS.cpp` |
| `SystemNative_*` (21) | `nativeaot/Runtime/freertos/SystemNativeFreeRTOS.cpp` |
| `RhRegisterOSModule` | `nativeaot/Runtime/unix/UnixNativeCodeManager.cpp`, shared with Linux (see below) |
| `__sync_*_8`, per-task `__emutls_get_address` | `nativeaot/Runtime/freertos/PalFreeRTOSGlue.c` |
| `__security_cookie`, `RhCreateCrashDumpIfEnabled` | `startup.cpp`, `RuntimeInstance.cpp` (FreeRTOS branches) |
| `PopulateDebugHeaders` | Call skipped on FreeRTOS (DebugHeader.cpp isn't built) |
| `YieldProcessor`, `g_pageSizeUnixInl` | `minipal/time.c`, `gcenv.freertos.cpp` |
| `Assert` | Real bug: `rhassert.cpp` defined it with `uint32_t`, which is `unsigned long` on arm-none-eabi, while `rhassert.h` declares `unsigned int`. The definition now matches the header. |

### Decision: FreeRTOS glue compiled by the app

The runtime library doesn't include FreeRTOS headers. `FreeRTOSConfig.h` belongs to the app,
and a runtime built against one app's config would break the next app. Instead the runtime
calls a small C interface (`freertos/PalFreeRTOS.h`), and the app compiles
`freertos/PalFreeRTOSGlue.c` next to its own config. The glue also carries two fixes for
GCC's bare-metal runtime:

- **Per-task emulated TLS.** libgcc's `__emutls_get_address` (and the Pico SDK's) keeps one
  copy per program or per core, so the finalizer task would share the main task's runtime
  thread. The glue keeps a per-task array in a FreeRTOS thread-local storage slot. The Pico
  app uses `pico_set_thread_local_implementation(... global)` so the SDK doesn't define its own.
- **64-bit atomics.** ARMv8-M has no LDREXD/STREXD, so `__sync_*_8` are done in a critical
  section.

App build options (see the top of `PalFreeRTOSGlue.c`): `NATIVEAOT_GC_HEAP_SIZE`,
`NATIVEAOT_GC_HEAP_SECTION` (e.g. PSRAM), `NATIVEAOT_FROZEN_HEAP_SIZE`,
`NATIVEAOT_TASK_STACK_SIZE`, `NATIVEAOT_TLS_INDEX`.
The app's `FreeRTOSConfig.h` needs `configRECORD_STACK_HIGH_ADDRESS 1`,
`configUSE_TRACE_FACILITY 1`, recursive mutexes, event groups, a free TLS slot, (since
threads, below) timers with `INCLUDE_xTimerPendFunctionCall` and `INCLUDE_vTaskSuspend`, and
(since GC suspension, below) an ARMv8-M port with the MPU and TrustZone off; the glue checks
these with `#error`.

### Decision: GC heap sized by the app

On 32-bit the GC ignores the heap hard limit settings (they're `HOST_64BIT` only) and uses
16 MB segments with a 4 MB minimum. Under `TARGET_FREERTOS`:

- The OS layer reports the app's GC heap (`NATIVEAOT_GC_HEAP_SIZE`) as all of physical
  memory, and `VirtualReserve` hands out pieces of it. `VirtualCommit` zeroes.
- `get_valid_segment_size` (gc.cpp) sizes segments from that: SOH gets the biggest power of
  two that leaves room for LOH and POH (a quarter of SOH each) and 32 KB for the card and
  brick tables and the first handle table segment. (Until the thread pool work it was half
  the heap for SOH, which needed a power-of-two heap and wasted 32 KB of the sample's.)
- `IsValidSegmentSize` (gc.h) only requires whole 4 KB pages.
- The LOH threshold is an eighth of the SOH segment (16 KB for a 128 KB segment) instead of
  85,000 bytes. After a GC the segment GC keeps that much free at the end of the ephemeral
  segment, so at 85,000 live objects got about 40 KB of a 128 KB segment (see "Running out
  of GC heap early" in Step 7). NativeAOT's `GcAllocInternal` (`GCHelpers.cpp`) takes the
  threshold from the GC instead of assuming at least 85,000 bytes.
- Handle table segments are 16 KB instead of 64 KB (`handletableconstants.h`). 64 KB came
  from Windows' `VirtualAlloc` granularity; the real requirement is alignment >= size. A
  16 KB segment still holds 3072 handles.

The Pico 2 app uses 224 KB: 128 KB SOH (gen0 budget gets capped at half of that), 32 KB
LOH, 32 KB POH, 4 KB of card and brick tables, 12 KB of padding to align the 16 KB handle
segment, and the segment itself. With 64 KB handle segments it didn't fit, and
`Ref_Initialize` failed. The same math gives 128 KB for a 64 KB SOH. Objects of 16 KB or
more go to the LOH, whose segment is only 32 KB here, so very large arrays need a bigger
heap. Boards with PSRAM can raise the size and put the heap there with
`NATIVEAOT_GC_HEAP_SECTION`.

### Decision: Reuse the Unix code manager for stack walking

The first build used a stub code manager that failed fast on any stack walk. It's been
replaced by the Linux one (`unix/UnixNativeCodeManager.cpp`, `unix/UnwindHelpers.cpp`) with
the bundled llvm-libunwind:

- ILC emits standard ARM EHABI unwind tables (`.ARM.exidx`/`.ARM.extab`, personality
  routines `__aeabi_unwind_cpp_pr0/pr1`) for every managed method, same as on linux-arm.
- libunwind is built with `_LIBUNWIND_IS_BAREMETAL`, so it finds the table through the
  linker's `__exidx_start`/`__exidx_end` instead of the dynamic loader. The Pico SDK linker
  script defines both, and the managed entries land in the same table.
- `_LIBUNWIND_HAS_NO_THREADS`: the only lock guards the DWARF cache, which EHABI doesn't use.

Getting it to link took two more fixes:

- **No C++ exceptions in the runtime.** `nativeaot/CMakeLists.txt` adds `-fno-exceptions`
  and `-fno-asynchronous-unwind-tables` only for Unix hosts, and FreeRTOS isn't one since the
  HOST/TARGET fix. Without them the runtime referenced `__gxx_personality_v0`, which pulled
  in libstdc++'s exception support and libgcc's unwinder, and that clashes with libunwind's
  `_Unwind_*` symbols.
- **`libstdc++compat`.** The runtime's malloc-based nothrow `new`/`delete` shim is now built
  for FreeRTOS too, and the Pico app links it with `PICO_CXX_DISABLE_ALLOCATION_OVERRIDES`
  so the SDK's own `new`/`delete` don't collide with it. libstdc++'s nothrow `new` would
  drag the exception machinery back in.

Also `Unwind-EHABI.cpp` (.NET's `pos` patch) declared a `uint32_t*` where it needs
`unw_word_t*`. Those are the same type on Linux but not on arm-none-eabi.

## Step 7: Run on the Pico 2

Status (2026-12-12): **runs**. On a Pico 2 (RP2350 A2) over USB serial:

```
pico2_hello booted, usb connected: 1
starting managed Main
managed Main returned 42
exit(42)
```

Runtime startup through `Main` returning takes under a second.

Flash `pico2_hello.uf2` (hold BOOTSEL, then copy it to the drive or run
`picotool load -x pico2_hello.uf2`), or load `pico2_hello.elf` through a Debug Probe with
OpenOCD. Output goes to USB CDC and UART0. At boot the app waits up to 15 s for a host to
open the USB serial port, since USB CDC drops anything printed before that.

**Crash log.** `crash_log.c` keeps a copy of everything printed in RAM. On `exit`, `abort`
(the runtime's `RhFailFast`), an SDK `panic` or a HardFault, it writes the copy to the last
flash sector and reboots into BOOTSEL, so the next build loads without a replug. The bootrom
clears SRAM on the way into BOOTSEL, which is why it goes to flash. Read it back with:

```bash
picotool save -r 0x103ff000 0x10400000 crash_log.bin
```

HardFaults add the stacked `pc`, `lr` and the fault status registers.

Two problems showed up on the first runs:

- **GC heap too small for a 64 KB handle segment.** Found through the crash log (a debug
  assert in `Ref_Initialize`'s cleanup path). Fixed by the 16 KB handle segments above.
- **USB never enumerated.** With `configSUPPORT_STATIC_ALLOCATION 0`, the RP2350 port's
  pre-main constructor calls `xEventGroupCreate()`. FreeRTOS leaves interrupts masked
  (BASEPRI = `configMAX_SYSCALL_INTERRUPT_PRIORITY`) after any allocation made before the
  scheduler starts, so the USB IRQ never ran during `stdio_init_all()`. Fixed by turning on
  static allocation with `configKERNEL_PROVIDED_STATIC_MEMORY 1`.

**GC (2026-12-12): works.** `App/Program.cs` builds a 2000-node linked list (1000 until
2026-12-14, see "Running out of GC heap early" below) while churning
256-byte garbage arrays, so gen0 collections (and compaction) run with the list reachable
only from `Main`'s frame, then forces one more with `GC.Collect()`. Every node survives
intact and `GC.CollectionCount(0)` is at least 2.

**Exceptions (2026-12-12): work.** `App/Program.cs` also throws three frames deep through a
`finally` in each frame and catches with a `when` filter (all four finallys run), and catches
a `DivideByZeroException` thrown by the runtime's helper. Two bugs showed up:

- **`PalVirtualAlloc` wasn't page-aligned.** It used `calloc`; `AllocHeap` (first used on
  the exception path) asserts page alignment, like `VirtualAlloc` gives. Now
  `aligned_alloc(OS_PAGE_SIZE, ...)` plus `memset`.
- **Short enums.** arm-none-eabi GCC sizes enums to fit their values, so the runtime's
  `EHClauseKind` was 1 byte while ILC's managed `RhEHClauseKind` is 4 (Linux ABI). Managed
  code read 3 bytes of stack garbage with every EH clause kind, didn't recognize the
  `finally` clauses and skipped them; catches happened to work. The FreeRTOS toolchain file
  now passes `-fno-short-enums`. This affects every enum-typed field managed code shares
  with the runtime, not just EH. The Pico SDK, newlib and the app's C code keep
  variable-size enums; nothing crosses that boundary with an enum, so the app links with
  `--no-enum-size-warning`.

**NullReferenceException (2026-12-12): works**, for null field reads and writes.

- **The problem.** For offsets under 2 KB (`osPageSize / 2 - 1` for Linux targets), ILC
  emits a plain load or store and counts on it faulting near address 0. On the RP2350,
  address 0 is the bootrom, so a null field read returned ROM bytes (confirmed: the test
  read `ldr r0, [r0, #8]` from address 8 and carried on). The MPU can't help: FreeRTOS
  tasks run privileged here, and the ARMv8-M MPU always lets privileged code read.
- **Making it fault.** The RP2350's `ACCESSCTRL_ROM` register can shut core 0 out of the
  ROM. A blocked load or store then raises a precise bus fault (escalated to HardFault)
  with the address in BFAR.
- **Turning the fault into an exception.** The app's `fault_handler.c` passes data bus
  faults to the runtime's new `PalFreeRTOS_HandleFault` (`PalFreeRTOS.cpp`). That calls the
  same `RhpHardwareExceptionHandler` Linux uses (`EHHelpers.cpp`, now built for FreeRTOS)
  and, for a fault in managed code, rewrites the stacked exception frame so the exception
  return resumes in `RhpThrowHwEx`, the same trick as redirecting a signal context.
- **Native code opens the ROM explicitly.** The bootrom is also a library the SDK calls:
  flash erase/program (flash can't execute code while it's being written) and reboots into
  BOOTSEL, including picotool's reset request and the 1200 baud reset. The sample locks the
  ROM once before managed `Main` (`rom_guard.h`), and native code opens it around such calls
  with `rom_guard_begin`/`rom_guard_end`, which keep interrupts off in between so no managed
  code can run while it's open. The SDK functions that call the bootrom (flash erase,
  program, cache flush, raw commands, unique ID, and both BOOTSEL reboot functions) are
  wrapped that way with the linker's `--wrap`. Any other bootrom access from a task while
  it's locked is a HardFault, and the crash log says what happened. A managed API that
  writes flash would P/Invoke into native code that goes through these wrappers. Nothing the
  SDK runs routinely touches the ROM: `memcpy`/`memset` run from RAM, and float and double
  math use the FPU and the DCP.
- **Native code also reads address 0 by accident.** TinyUSB keeps endpoint 0's control
  register pointer at NULL (endpoint 0 has none) and reads through it on every control
  transfer (`rp2040_usb.c`, `hw_endpoint_start_next_buffer`). That's harmless with the ROM
  readable and a HardFault with it locked; it showed up as picotool's reset request
  crashing the app. Other libraries may well have similar reads. Two pieces cover it:
  - Interrupt handlers get the ROM on demand. When one hits the locked ROM, the fault
    handler opens it and pends PendSV, and a wrapper around FreeRTOS's `PendSV_Handler`
    locks it again. PendSV is the lowest priority exception, so it runs after every other
    handler and before the core returns to a task; managed code only runs in tasks, so it
    never sees the ROM open.
  - Native code running in a task still has to open the ROM explicitly. TinyUSB's
    `tud_task_ext` is wrapped, since USB stdio runs it from whichever task is printing.

  Tested on the board: null reads and writes, the exit path (flash write plus BOOTSEL
  reboot), picotool's reset request while the app runs with the ROM locked, and USB serial
  output during managed code.

The ROM part is RP2350-specific and lives in the sample, not the runtime. Another chip
needs its own way to make low addresses fault and then calls `PalFreeRTOS_HandleFault`.

**Console (2026-12-13): works.** `Console.WriteLine` goes out over USB serial; the sample
now prints a line per check:

```
Hello from C# on the Pico 2
GC: pass
exceptions: pass
null references: pass
managed Main returned 42
```

The Unix console code needed 25 more `SystemNative_*` imports, all in
`SystemNativeFreeRTOS.cpp` except the errno ones:

- **Standard streams**: `Dup`, `Write`, `Read` and `Close` work on stdin, stdout and stderr
  through newlib's `read`/`write`, which the Pico SDK sends to its stdio. `Dup` hands back the
  same descriptor and `Close` leaves the standard streams open, since there's nothing else to
  duplicate.
- **Not a terminal**: `IsATty` returns 0, so `Console` treats input and output as redirected
  and sends no terminal control sequences, which is what a serial log wants. The terminal
  calls it still makes on first use (`InitializeTerminalAndSignalHandling` and friends)
  succeed and do nothing.
- **No file system or users**: the file calls `Console` references for loading a terminfo
  database (`Open`, `Stat`, `FStat`, `Read`, `PRead`, `LSeek`, `FLock`, `Unlink`) fail with
  `ENOENT`/`EBADF`/`ESPIPE`. `GetPwUidR` reports no such user, `GetEUid` is 0 and `GetCwd`
  is `/`. With no `TERM` environment variable, none of these actually run.
- **errno**: `ConvertErrorPlatformToPal`, `ConvertErrorPalToPlatform`, `StrErrorR`,
  `GetErrNo` and `SetErrNo` are System.Native's own `pal_errno.c`, built into the runtime,
  rather than a second copy of its ~600-line mapping. It needs System.Native's
  configure-generated `pal_config.h` and `<netdb.h>`; `Runtime/freertos/systemnative/` has
  stand-ins, put on the include path for System.Native's files only.

**Console input (2026-12-13): works.** `Console.ReadLine` reads from USB serial. The sample
asks for a line and echoes it back:

```
Type a line:
You typed: hello from the PC
managed Main returned 42
```

- **Reading stdin**: input goes through the same `SystemNative_Read`, so it lands in newlib's
  `read`. The Pico SDK's `_read` is weak and spins until a character shows up, which keeps
  the calling task running and starves every lower-priority task. The sample's
  `stdio_input.c` replaces it: it polls the SDK's stdio, sleeps a tick between polls, and
  returns end of file when no host has the USB serial port open. With nobody attached,
  `ReadLine` returns `null` and the sample prints `No input` instead of hanging.
- **Five more imports**: `InitializeConsoleBeforeRead`, `UninitializeConsoleAfterRead` and
  `ReadStdin` belong to the terminal reader, which never runs since stdin isn't a terminal,
  but the app still references them. The first two do nothing and `ReadStdin` calls `Read`.
  `SNPrintF_1S` and `SNPrintF_1I` are System.Native's own `pal_string.c`, built like
  `pal_errno.c`.
- **A stray NUL**: the first line read started with a 0x00 byte. The sample has UART stdio on
  as well, and the SDK leaves the RX pin's reset pull-down alone, so with nothing wired to RX
  the UART sees the low line as a break and queues a zero byte. `main.cpp` pulls RX up before
  `stdio_init_all()`.

**Doubles (2026-12-13): work, emulated.** The M33's FPU is single precision only, and ILC
(compiling for linux-arm) does double math with VFP instructions on d registers. The first
one the sample hit, a `vmov.f64`, was an undefined instruction:

```
HardFault: pc=10095812 lr=10095813 xpsr=61100000 exc_return=ffffffed cfsr=00010000 hfsr=40000000
```

The stock ILC package can't be told to avoid them, so the fault handler now calls the
runtime's `PalFreeRTOS_EmulateDoubleInstruction` (`VfpDoubleEmulation.cpp`) on an undefined
instruction:

- **What it covers**: the double precision forms RyuJIT's ARM32 emitter has
  (`jit/instrsarm.h`): `vadd`, `vsub`, `vmul`, `vdiv`, `vmov`, `vabs`, `vneg`, `vsqrt`,
  `vcmp` (also against zero), and `vcvt` between double and float, int32 and uint32 (rounding
  toward zero and saturating, like the hardware). Anything else still goes to the crash log.
- **How**: the arithmetic runs through the C library's `__aeabi_d*` routines. Operands and
  results are the task's registers: d0-d7 and FPSCR in the extended exception frame (the core
  stacks them lazily, so the emulation runs an FPU instruction first to make it write them),
  d8-d15 still live in the FPU. A naked wrapper copies d8-d15 out, runs the C code on the
  copy and loads it back, so no compiler-generated save and restore can undo the result. Then
  the frame's pc moves past the instruction.
- **Cost**: one fault per instruction. A `vmul.f64` in a loop took about 1.9 us with the
  emulation built at -O2 (about 290 cycles at 150 MHz), against 40 ns for the same loop in
  single precision. With the Debug runtime it's about 6 us.
- **Subnormals**: the Pico SDK's default double routines run on the RP2350's double
  coprocessor and flush subnormals to zero, so `double.Epsilon * 4` comes out as 0. libgcc's
  routines follow IEEE 754, but each emulated instruction took about 15% longer (2.2 us) and
  they cost about 9 KB of RAM, since the SDK's linker script runs libgcc from RAM. The sample
  keeps the SDK's default and lets you pick libgcc with the SDK's own
  `-DPICO_DEFAULT_DOUBLE_IMPL=compiler`. CMake passes the choice to the C# build
  (`SubnormalDoubles`), and check 38 expects 0 or 4 to match. Both pass on the board.
  Getting MSBuild to recompile when only that define changes took `BuildOnlySettings` in the
  sample's `IlcObject` target: without it `BuildingProject` stays false, and the SDK skips the
  input hash that includes `DefineConstants`.
- **Runtime helpers and libm**: conversions to and from `long` go through runtime helpers and
  `Math.Sin` and friends through libm, all native code built for the M33, so they don't fault.

ILC folds double math on constants and on statics that are never written, so the sample's
check passes its inputs through a method it won't inline.

**Stack overflow (2026-12-13): detected, fatal.** Typing `overflow` at the sample's prompt
recurses until the 16 KB managed task runs out of stack. The hardware catches it: the
FreeRTOS port sets the M33's PSPLIM to the bottom of each task's stack, so the push that
would cross it is a UsageFault (STKOF, escalated to HardFault) instead of a write into
whatever `malloc` put below the stack. The first run's crash log had
`cfsr=00100000` (STKOF) with nonsense for pc and xpsr:

```
HardFault: pc=10095d91 lr=10095da1 xpsr=10095da1 exc_return=ffffffed cfsr=00100000 hfsr=40000000
```

The core couldn't stack the exception frame either (it would have gone below the limit too),
so the "frame" is just the return addresses at the bottom of the stack. The fault handler now
checks STKOF first, before trusting the frame for anything, and logs
`HardFault: stack overflow in task 'managed'` before saving the log and rebooting. That's
fatal, like a stack overflow in any .NET process; the runtime prints "Process is terminating
due to StackOverflowException." for it on Linux, but needs the faulting PC to know it was
managed code, and there isn't one here.

While looking at stack limits: `RuntimeHelpers.TryEnsureSufficientExecutionStack` returns
false at the top of `Main`. NativeAOT's CoreLib wants 64 KB of stack left on 32-bit targets
(`RuntimeHelpers.NativeAot.cs`), and the whole managed task is 16 KB, so the check always
fails here and `EnsureSufficientExecutionStack` always throws. (Fixed on 2026-12-22; see
"`EnsureSufficientExecutionStack`" below.)

**Running out of GC heap early (2026-12-14): fixed.** Adding
`Console.WriteLine($"x: {true}")` before the checks made most runs end in the SDK's
`*** PANIC *** Out of memory` during the GC check. That turned out to be two problems:

- **The GC gave live objects only about 40 KB of the 128 KB SOH segment.** After a GC, the
  segment GC wants `END_SPACE_AFTER_GC` free at the end of the ephemeral segment, so the
  largest small object still fits. That's the LOH threshold, 85,000 bytes, plus one minimum
  object. The GC's `oom_info` showed what happened: after a compacting gen2 GC, 42,144 bytes
  of the segment were in use (about 30.5 KB of live objects plus 11.6 KB of gaps, about
  12 bytes per list node, since the GC pads short plugs when it moves them). That plus the
  4 KB segment header left 84,872 bytes at the end, 140 short. The GC tried to add a
  segment, which the fixed heap can't do, and allocation failed with `oom_low_mem`
  (`fgm_reserve_segment`). The interpolated string's `ArrayPool` state was just enough to
  cross the line, and how close a run came depended on timing. With the default 192 KB heap
  (64 KB SOH segment) the rule could never be met at all. Fixed by scaling the LOH threshold
  to an eighth of the SOH segment on FreeRTOS (see "GC heap sized by the app"), which leaves
  live objects about 100 KB. The sample's GC check now builds 2000 nodes, which fails
  every time without the fix.
- **An unhandled exception ends in an SDK panic.** The `OutOfMemoryException` was unhandled,
  and the crash report calls `GetType()` on it. When a type has no `RuntimeType` yet, CoreLib
  makes one on its frozen object heap, which reserves 4 MB through `SystemNative_MMap`. That
  `calloc`s the whole 4 MB, and the SDK panics when `calloc` fails. An unhandled
  `KeyNotFoundException` ends the same way. Fixed separately, see the next section.

**Unhandled exceptions (2026-12-14): reported.** Typing `throw` at the sample's prompt now
ends the run with .NET's message instead of the SDK panic:

```
Unhandled exception. System.InvalidOperationException: You typed throw
   at app!<BaseAddress>+0x8a8
   at app!<BaseAddress>+0x7b4
   at app!<BaseAddress>+0x4dc62
exit(1)
```

(Those are the frames after the module handle change below; at first they were offsets from
an arbitrary RAM address.)

That took two fixes, since getting past the panic exposed a second out of memory:

- **A frozen object heap that fits.** CoreLib's frozen object heap holds the `RuntimeType`
  objects `GetType()` makes at run time (16 bytes each on 32-bit). It reserves 4 MB with
  `PROT_NONE` and commits it 64 KB at a time with `MProtect`, which needs an MMU to cost
  nothing. Those sizes are constants in the stock CoreLib. Instead, the app sets aside a
  small frozen heap (`NATIVEAOT_FROZEN_HEAP_SIZE` in `PalFreeRTOSGlue.c`, 2 KB by default),
  and `SystemNative_MMap` hands it out for the reservation. `RhRegisterFrozenSegment` only
  tells the GC about the real size, so the GC never sees a 4 MB range that could overlap
  the GC heap. CoreLib reports every allocation through `RhUpdateFrozenSegment`, before it
  writes anything past the new object's MethodTable, so that's where the runtime stops with
  "The frozen object heap is full; raise NATIVEAOT_FROZEN_HEAP_SIZE" instead of writing past
  the buffer (tested with a 32-byte frozen heap). `SystemNative_MMap` also returns null on
  failure now, like System.Native's version, instead of -1.
- **No stack trace metadata.** With `GetType()` working, `Exception.ToString()` threw
  `OutOfMemoryException`, so CoreLib's crash handler gave up after "Unhandled exception. ".
  The stack trace formatter builds a 20-byte entry per method as one array, and with
  thousands of methods that's more than the GC heap can give one object. Turning off
  `StackTraceSupport` in `App.csproj` fixed it, and saved about 112 KB of flash. (Turned back
  on 2026-12-22; see "Method names in stack traces" below.)

The exceptions check now also checks `ToString()` on a caught `DivideByZeroException`,
which panicked before.

**Readable stack frames (2026-12-14).** Without metadata, CoreLib prints each frame as
`<module name>!<BaseAddress>+0x<ip - module handle>`, and it treats a null handle as "no
module", so the offset can't simply be the address. The module handle used to be the address
of a static `char` in RAM, so the offsets meant nothing without a lookup and some 32-bit
arithmetic. `PalGetModuleHandleFromPointer` now returns the start of the `__managedcode`
section (ld's `__start___managedcode`, which the bootstrapper uses too), so every offset is
section relative and `addr2line -j __managedcode` resolves it as printed (see the sample's
README). Nothing else reads the handle's value: it's only registered with the code and type
managers and handed back to CoreLib.

**P/Invoke (2026-12-14): works.** The sample's GPIO check blinks the LED from C#: it calls
the SDK's `gpio_init` and small wrappers in `app_gpio.c` (the SDK's `gpio_set_dir`,
`gpio_put` and `gpio_get` are `static inline`, so there's no symbol to bind to), reads the
pin back after each change, and checks that `Thread.Sleep` waited. The one thing it needs is
`<DirectPInvoke Include="pico" />` in `App.csproj`, so ILC emits direct calls for
`[DllImport("pico")]`. Without it, ILC binds P/Invokes at run time through `NativeLibrary`,
and the link fails on `SystemNative_LoadLibrary`, `GetProcAddress` and friends, since there's
no `dlopen`. The usual GC transitions around the calls (`RhpPInvoke`) already worked, since
every `SystemNative_*` call goes through them.

**Threads (2026-12-14): work.** The sample's threads check has two threads take turns on a
`lock` (yielding while they hold it, so the other one has to wait), throw and catch on each,
and has `Main` join them. The thread cleanup check starts and joins 20 threads one after
another. Getting there took:

- **`SystemNative_CreateThread`.** It was the only missing symbol once the app used
  `Thread`. It starts a FreeRTOS task (`PalFreeRTOS_CreateTask` now takes a stack size, 0 for
  `NATIVEAOT_TASK_STACK_SIZE`). FreeRTOS has nothing like the pthread key destructor that
  detaches a thread on Unix, so the task calls `RuntimeThreadShutdown` itself when the thread
  returns. That runs the managed exit callback `Join` waits on. The glue then frees the task's
  emulated TLS (each object now keeps its `malloc` pointer so it can be freed).
- **Room for the stacks.** Runtime startup took 68 KB of the sample's 100 KB `malloc` heap,
  leaving room for one 8 KB thread stack. The biggest piece was the GC's mark list: at least
  8192 entries, 32 KB on 32-bit, and it can grow to 64 KB. It only saves the plan phase from
  walking the ephemeral segment, so on FreeRTOS it's a fixed 1024 entries (`gc.cpp`). Startup
  takes 39 KB now.
- **Freeing ended tasks right away.** A task that deletes itself gets its stack freed by the
  idle task, which never ran in a loop that starts and joins threads. `Main` was always ready,
  so a few threads in, `Thread.Start` ran out of memory. Ended tasks are now deleted by the timer task, which
  frees them on the spot. `PICO_MALLOC_PANIC=0` in the sample makes running out an
  `OutOfMemoryException` from `Thread.Start` instead of an SDK panic.
- **One lock for `malloc`.** heap_3 suspends the scheduler around FreeRTOS's allocations, and
  the SDK guarded `malloc` with a mutex that blocks through FreeRTOS. When the timer task freed
  a stack while another task was preempted inside `malloc`, heap_3 tried to wait on that mutex
  with the scheduler suspended, and FreeRTOS asserted. The sample turns the mutex off
  (`PICO_USE_MALLOC_MUTEX=0`) and makes newlib's `__malloc_lock` suspend the scheduler too
  (`main.cpp`).
- **Real runtime locks.** minipal's mutex, behind every `Crst`, the GC's critical sections and
  the handle table, was still the no-op stub from Phase 3. A thread detaching during a GC
  removed itself from the thread list while the GC was walking it (a debug assert caught it).
  It's a FreeRTOS recursive mutex now. The `pthread_self` stub the lock owner checks use
  returned 1 for every thread; it returns the current task now.

250 threads started and joined in a row leave the heap where it started.

**GC suspension (2026-12-14): works.** Until now a GC waited for every other managed thread
to wait, sleep or call native code, so a thread busy in managed code held it up. Two checks
run a forced, compacting GC while another thread spins: one in a loop with no calls, and one
that spends its time in a method with no calls and no loop. Before the fix the GC waited
seconds for the loop to run out.

With one core, the thread to stop isn't running, and the port's PendSV handler saved its
registers on its stack. `PalHijack` suspends the scheduler, reads them (the glue's
`PalFreeRTOS_GetSavedRegisters`, since where they are depends on the port), and calls
`Thread::HijackCallback`, as Windows does after `SuspendThread`. A loop with no calls is fully
interruptible, so the GC redirects that thread (`FEATURE_SUSPEND_REDIRECTION`, now on for
FreeRTOS): the saved pc becomes `RhpSuspendRedirected`, which waits for the GC, then
`PalRestoreContext` puts back every register, the flags and the FPU state. The spinner keeps an
object the GC moves in r1, a register only the exception frame saves, and checks it afterwards
along with its loop counters. The method with no safe points gets its return address hijacked
instead and stops in `RhpGcProbeHijack`, which hadn't run on FreeRTOS before. With the
redirect turned off, that check still passed and the loop check failed, so each check covers
the path it's meant to.

**Thread pool, timers and `async` (2026-12-15): work.** Three checks: work items and
`Task.Run` on the pool, a `Timer` and `Task.Delay`, and an `async` method that awaits
`Task.Delay`, `Task.Run` and `Task.Yield`. In order of what broke:

- **Two missing imports.** The link failed on `SystemNative_GetSystemTimeAsTicks`
  (`DateTime.UtcNow`; uptime, since there's no wall clock) and
  `SystemNative_GetCpuUtilization` (for the pool's gate thread; 0%, since FreeRTOS keeps no
  per-process CPU time).
- **RAM.** ILC's unpacked type data (`.hydrated`) went from 90 KB to 132 KB with the new
  types, which left 50 KB of `malloc` heap, and runtime startup failed. Turning off ILC's
  compression doesn't help: the same data goes in `.data` instead. The GC heap had room to
  give, though: the segments, tables and handle table use 224 KB of the sample's 256 KB, and
  the rest was there only because segment sizing needed a power-of-two heap. Sizing segments
  to fit (`get_valid_segment_size`) let the heap drop to 224 KB with the same segments.
  Shrinking the runtime's crash info buffer (8 KB to 2 KB) and turning off the Java GC bridge
  (8 KB in Debug builds) gave a little more.
- **256 KB thread stacks.** CoreLib asks for 256 KB for the pool's gate thread (and wait
  thread), so `Thread.Start` ran out of memory and the pool failed fast. Requests bigger than
  `NATIVEAOT_TASK_STACK_SIZE` now get that size.
- **One worker too many.** The pool's hill climbing raised its worker target to 2, and the
  second worker left 1.6 KB of `malloc` heap; in one run it didn't fit. On one core more
  workers don't get more done, so the sample turns hill climbing off, and about 10 KB is left
  after the checks: the pool runs a worker, a gate thread and a timer thread, each about 9 KB.

**ILC's type data (2026-12-15).** At 132 KB, `.hydrated` was a quarter of the RAM. It's what
ILC stores compressed (`--dehydrate`) and the runtime unpacks at startup: 63 KB of method
tables for 1110 types (36 KB of it generic instantiations: collections, enumerators,
comparers), 64 KB of string literals (773, nearly all CoreLib exception messages, which ILC
inlines), and 8 KB of dictionaries, dispatch cells and statics. ILC settings, measured one at
a time on the sample:

| Setting | `.hydrated` | Code |
|---------|-------------|------|
| none | 135,068 | 514,762 |
| `UseSystemResourceKeys=true` | 116,076 | 520,330 |
| `OptimizationPreference=Size` | 135,276 | 490,390 |
| `IlcFoldIdenticalMethodBodies=true` | no change | no change |
| `EventSourceSupport=false` | no change (already off) | no change |
| `DebuggerSupport=false` | no change | no change |
| `IlcDehydrate=false` | 0, but `.data` grows by 135 KB | no change |

Only resource keys pay off in RAM, so the sample turns them on and has about 29 KB of
`malloc` heap left after its checks instead of 10 KB. The other 45 KB of strings are mostly
the keys themselves (UTF-16, about 60 bytes each), AppContext switch names and encoding
names. Keeping the method tables and literals in flash, which they could be since nothing
writes them, would take an ILC change: with dehydration off it puts them in `.data`.

**Method tables in flash (2026-12-20).** ILC puts method tables in `.data` on non-Windows
targets, where a shared library or PIE couldn't keep their absolute pointers in read-only data
without text relocations. Windows targets get them read-only, which shows the runtime doesn't
write them, and a static image like the sample's has no such problem. ILC built from this
repo now has `--readonly-method-tables`, which does the same for any target, and the sample
uses it with `IlcDehydrate=false`. `App.csproj` builds that ILC (`UseRepoIlc`) and takes the
JIT from the SDK's ILC package. In the object, `.hydrated` (118,296 bytes) is gone, `.data`
went from 7,480 to 60,592 bytes and `.rodata` from 181,756 to 155,220 (the compressed blob
left it, the method tables came in). Static RAM ends 65,052 bytes lower, so the `malloc` heap
went from 112 KB to 176 KB and about 85 KB is left after the checks instead of 21 KB.

Writes to the RP2350's flash are dropped without any error, so a passing run alone doesn't
prove nothing writes the method tables. With MPU region 0 making flash read-only from the start
of `Main` (now `flash_guard.c`, kept on in the sample), every check passed, and a deliberate
write afterwards faulted with `MMFAR` at its address. `Main` took the same time as with
hydrated method tables, within 0.5%. Two things stay in `.data`. String literals and other
frozen objects can't move, despite the guess above: a `lock` on one, or its hash code, writes
to its object header. Generic dictionaries (3 KB) would go in a foldable read-only section,
which ILC emits as COMDAT groups that the objcopy step patching `.ARM.attributes` can't
rewrite.

**String literals in flash (2026-12-21).** Of the 48 KB frozen object region left in `.data`,
782 string literals took 45,760 bytes. The other 2.4 KB stays: 140 preinitialized objects
(arrays and enumerator singletons that code can change) and 15 `RuntimeType` objects, which
fill in a field the first time reflection uses them. A literal's characters never change,
and the GC doesn't write to frozen objects outside its own address range, which flash is. The
object header is the problem: `RuntimeHelpers.GetHashCode` (and so `ConditionalWeakTable`
and `ReferenceEqualityComparer`) stores an identity hash code there the first time, and
`lock` stores the lock state. ILC built from this repo now has `--readonly-string-literals`,
which puts literals in a second frozen object region in `.rodata`, each with an identity
hash code already in its header (the same bits `ObjectHeader.cs` sets), so hashing one only
reads. CoreLib's startup code registers only the first region with the GC, and the sample
uses CoreLib from the SDK's package, so `RhpCreateTypeManager` registers the new region
natively. Locking on a literal still writes the header. CoreLib could keep lock state for
read-only objects in a side table, but that needs a CoreLib built from this repo, so for now
it faults, and the crash log says to look for a lock on a literal.

The sample uses the option. In the object, `.data` went from 60,592 to 14,848 bytes, and
static RAM ends 49,152 bytes lower (some of that is alignment padding that moved), so the
`malloc` heap went from 176 KB to 224 KB, and about 132 KB is left after the checks instead of
85 KB. Every check passed with the flash guard on. A test build showed that a literal's
identity hash code matched the one ILC computed and stayed the same between calls,
`ConditionalWeakTable` accepted a literal as a key, and locking on a string built at run time
worked. Locking on a literal then faulted in `RhpLockCmpXchg32`, with `MMFAR` at the literal's
header. `UseSystemResourceKeys` now saves 19 KB of flash instead of RAM, so the sample turned
it off; RAM didn't change, and the object's `.rodata` grew by 19,876 bytes. The sample's
`App/.globalconfig` also makes CA2002 a build error. CA2002 rejects a `lock` or
`Monitor.Enter` on anything typed as `string`, including strings built at run time, because
the compiler can't tell those from literals. It doesn't see a literal stored as `object` or a
lock inside a library. A test file with `lock ("x")` failed the CMake build.

**CoreLib from this repo (2026-12-21).** Three open items need CoreLib changes:
`EnsureSufficientExecutionStack` (limitation 6 in the status doc), `Thread.Priority`, and a
side table that would make literals lockable. So `App.csproj` now builds NativeAOT's CoreLib,
TypeLoader, Reflection.Execution and StackTraceMetadata from this repo (`UseRepoCoreLib`) and
points `IlcSdkPath` at them, which the ILC package's targets read those four from. The other
framework libraries still come from the 10.0.16 runtime package; this branch is 10.0.17, so
CoreLib's internals still match theirs. CoreLib compiles in the runtime's `AsmOffsets.cs`,
which the runtime build generates, so the CMake build passes `NATIVEAOT_LIB_DIR` along and
reruns the App step when that file changes. The CoreLib is linux-arm with the FreeRTOS
runtime's offsets.

That build gets its own artifacts folder, `artifacts/freertos-corelib`. Sharing
`artifacts/` with the ILC build made CoreLib recompile on every App build. Both builds build
ILLink's projects, but with different global properties (CoreLib's has `TargetOS=linux` and
`TargetArchitecture=arm`), so each one deleted or rewrote generated files in their obj folders
that the other had made. The CoreLib build also runs with `-nodeReuse:false`. Reused MSBuild
nodes keep the path they first loaded each repo file by, so after a build started from a
lowercase `c:\` working directory, `ProjectDir` changed case in the generated editorconfig
files and some assemblies recompiled. With both, the CoreLib step is a no-op of about 7
seconds; the first build takes about 40 seconds.

The image came out 8 bytes smaller, RAM didn't change, and the board logs were identical to
those with the package's CoreLib.

**`EnsureSufficientExecutionStack` (2026-12-22): fixed.** CoreLib's
`GetSufficientStackLimit` keeps 64 KB in reserve on 32-bit targets (128 KB on 64-bit), the
room it assumes a non-recursive call chain needs, exception handling and GC included. A
stack no bigger than that got a limit at its top, so the check failed everywhere on this
board, and Regex and System.Text.Json acted as if every stack were full. Now the reserve is
the smaller of that and half the stack, which changes nothing for stacks of 128 KB or more.

A probe on fresh 8 KB threads measured what has to fit below the frame that calls the check:
a GC took 2,148 bytes, throwing and catching an exception 1,220, formatting it with
`ToString` 1,524, and a GC inside the catch block 3,228, the most, since the handler runs on
top of the exception dispatch's frames. So half of an 8 KB stack is enough, with about 800
bytes to spare. The new "execution stack" check recurses until the check fails, then lets
`EnsureSufficientExecutionStack` throw and runs a GC in the catch block, on the 16 KB managed
task and on an 8 KB thread. With CoreLib unchanged it failed at the top of `Main` (code 80);
with the fix, the thread got 480 calls deep and had 936 to 952 bytes left at the end
(two runs), and every other check's output stayed the same.

**Method names in stack traces (2026-12-22): work.** With `StackTraceSupport` on,
`System.Private.StackTraceMetadata` decoded ILC's whole RVA-to-method table into one array of
20 bytes per method and sorted it, the first time it formatted a stack trace. Thousands of
methods made that more than the GC heap can give one object, so the exceptions check's
`ToString()` threw `OutOfMemoryException`, and so did CoreLib's crash handler formatting it,
which printed "Unhandled exception." and stopped (exit 1). Each entry in ILC's encoded table
only stores what changed from the entry before it, so the table can't be searched from the
middle. Now, when the copy would take more than a sixteenth of what
`GC.GetGCMemoryInfo().TotalAvailableMemoryBytes` reports (the 224 KB GC heap here, so 14 KB),
each lookup reads the table from the start until it finds the method. That doesn't allocate
anything, and on a desktop or server the copy still gets made.

On the board, formatting a two-frame trace took 21 to 26 ms, about 10 ms a frame. The
exceptions check now also looks for `Program.Divide(` and `Program.CheckExceptions(` in the
text (codes 14 and 15), and an unhandled exception prints `at Program.EchoLine() + 0xeb`
instead of `at app!<BaseAddress>+0x8a8`. The metadata takes 142,856 bytes of flash and static
RAM grew 208 bytes.

**`Thread.Priority` (2026-12-22): works.** NativeAOT's CoreLib ignored it on Unix:
`SetPriorityLive` did nothing and `GetPriorityLive` always said `Normal`. To change another
thread's priority, CoreLib needs to name that thread to the OS, and the Unix code didn't keep
anything to name it by. Now each thread records `RhCurrentOSThreadId()` on itself, which on
FreeRTOS is the task handle: an existing thread when it gets its `Thread` object, and a new
one in `ThreadEntryPoint`, where it also applies the priority it was given before `Start`.
That used to happen on the creating thread, right after creating it, before the new thread's
id exists. `StartCore` holds the thread's lock until the new thread reports itself started,
so the setter can't run in between. The runtime gets two QCALLs, `RhSetThreadPriority` and
`RhGetThreadPriority`, over new PAL functions: Unix keeps doing nothing, and FreeRTOS calls
the glue, which maps `Normal` to `tskIDLE_PRIORITY + 1` with one FreeRTOS priority per step
(the glue also requires `INCLUDE_vTaskPrioritySet` now). FreeRTOS has nothing below the idle
priority, so `Lowest` and `BelowNormal` share it. Reading uses `uxTaskBasePriorityGet`, so a
priority inherited from a mutex doesn't show.

The new "thread priority" check sets `AboveNormal` before `Start`, `Highest` on a running
thread from `Main`, and `Lowest` then `Normal` on `Main`, and reads each task's FreeRTOS
priority back. With CoreLib's old code it failed on the first of those (code 91); with the
new code it passed twice. "GC from a higher priority thread" now raises `Main` with
`Thread.Priority` instead of `vTaskPrioritySet`.

**Multi-core, step 1 (2026-12-22): the SMP kernel, everything on core 0.** The kernel the
sample always used is Raspberry Pi's SMP port, built for one core. Reading it and the
runtime's suspension code for what a second core breaks found these:

- The context switch saves registers the same way with two cores (`portasm.c` only looks up
  `pxCurrentTCBs[core]` instead of `pxCurrentTCB`), so `PalFreeRTOS_GetSavedRegisters` still
  reads a switched-out task correctly. But a task running on the other core has nothing
  saved, and `vTaskSuspendAll` doesn't stop it, so `PalHijack` can't stop it for a GC.
- Critical sections become spinlocks shared by both cores, so the glue's 64-bit atomics and
  `PalFreeRTOS_EnterCritical` already exclude the other core. `main.cpp`'s `malloc` lock
  suspends the scheduler instead, which looked like it didn't (step 2 found that it does).
- `PalFlushProcessWriteBuffers` and the GC's `FlushProcessWriteBuffers` are a `dmb` on the
  calling core.
- Each core has its own MPU, so the flash guard only covers the core that set it up.
  `ACCESSCTRL_ROM` is one register with a bit per core, and the ROM guard's PendSV wrapper
  rewrote all of it on every context switch: one on core 1 would lock core 0 out of the ROM
  while core 0 had it open for a flash write.
- The crash log erased and programmed flash with interrupts off on core 0 only, while core 1
  could be running its idle task from flash.
- The port signals the other core with SIO doorbells (`vYieldCore`), not the mailbox FIFO.

Step 1 turns on two cores (`configNUMBER_OF_CORES 2`, `configUSE_CORE_AFFINITY 1`,
`configUSE_PASSIVE_IDLE_HOOK 0`) and keeps every task the app starts on core 0.
`configTASK_DEFAULT_CORE_AFFINITY` can't do that, since the idle tasks are created with it too
and core 1's would then never run there. So `main.cpp` creates Main's task with
`xTaskCreateAffinitySet`, `configTIMER_SERVICE_TASK_CORE_AFFINITY` pins the timer task, and
`PalFreeRTOS_CreateTask` gives each runtime task the affinity of the task that starts it,
asserting that it names exactly one core. The glue fails the build without
`configUSE_CORE_AFFINITY` when there's more than one core. The ROM guard's PendSV wrapper reads
SIO's CPUID and only relocks on core 0, and `save_and_reboot` calls `multicore_reset_core1`
before writing flash. That leaves core 1 in the bootrom's wait loop, running from ROM; its
handshake goes through the FIFO, which FreeRTOS doesn't use.

A probe build showed core 0 running `managed` and core 1 running `IDLE1`, with Main and a new
thread both limited to core 0 (affinity mask 1). Every check passed twice with output
identical to the single-core build, the crash log saved after a normal exit and after a stack
overflow's HardFault, and static RAM grew 1,196 bytes (core 1's idle task and the SMP
kernel's data) and flash about 7.6 KB.

**Multi-core, step 2 (2026-12-23): core 1 is safe for managed code.** The failing check came
first: the step 1 build with Main's task pinned to core 1 instead of core 0. Core 1 had never
been locked out of the bootrom, so the null reference check would read ROM, and the exit at the
end called `multicore_reset_core1` on core 1 itself. The board hung without saving a log or
rebooting, and it stayed off USB until it was replugged in BOOTSEL mode. Four things changed:

- **The ROM guard works per core.** Both cores share `ACCESSCTRL_ROM`, so `rom_guard.c` only
  sets or clears the calling core's bit, through the register's atomic set and clear aliases
  with the password in the written value. The PendSV wrapper now relocks on both cores, each
  clearing its own bit. `rom_guard_begin` and `rom_guard_open_from_interrupt` only open the ROM
  to the calling core.
- **Core 1 locks itself down when it starts.** The SDK runs its per-core initializers on core 1
  before FreeRTOS schedules anything there, so `main.cpp` adds one
  (`PICO_RUNTIME_INIT_FUNC_PER_CORE`, ordered after the SDK's own, which use the bootrom) that
  calls `rom_guard_lock` and `flash_guard_lock` on core 1. Each core has its own MPU, so core 1
  needs its own flash guard.
- **The crash log saves from either core.** Only core 0 can do the saving. Core 0 can park
  core 1 in the bootrom's wait loop with `multicore_reset_core1`, but there's no such place
  for core 0, which boots the app again when it comes out of reset. So a crash on core 1 forces
  TIMER1's last alarm interrupt, which `crash_log_init` routes to core 0's NMI through the
  EPPB, and waits; core 0's `isr_nmi` saves the log even with interrupts off. Before
  `multicore_reset_core1`, `save_and_reboot` opens the ROM to both cores for good
  (`rom_guard_unlock_all`), because core 1 restarts in the bootrom and its reset handshake
  would fault otherwise.
- **The `malloc` lock already covered both cores.** With the SMP kernel, `vTaskSuspendAll`
  takes a recursive spinlock (`portGET_TASK_LOCK`) and keeps it until `xTaskResumeAll`, so a
  `malloc` on the other core waits for it. That needed no code change.

A probe build ran Main on core 1 and a second task on core 0. It showed core 1 locked out of
the ROM with its MPU on, and core 0's ROM bit locked by its own context switches. An unlocked
counter that both cores incremented 300,000 times ended at 300,569, while the same increments
inside `vTaskSuspendAll` ended at exactly 600,000, and 100,000 rounds of `malloc`, fill, check
and `free` on each core found no corruption. Every check passed with Main on core 1, and the
exit's log was saved through the NMI. A second probe build wrote to flash from a task on
core 1. That write hit a HardFault with the flash guard's message (MemManage data access
violation at 0x10000000), and core 0 saved the log. The final build, with Main back on core 0,
passed every check twice with output identical to step 1's, and static RAM didn't change.

**Multi-core, step 3 (2026-12-23): a GC stops threads on the other core.** The failing check
came first: the step 2 runtime with nothing pinned. Main's task and the spinner in "GC with a
busy thread" then ran on different cores, and the GC took 500 ms or more (code 56).
`PalHijack` read the registers the spinner saved the last time it was switched out, which
were stale, because it was running on the other core.

FreeRTOS has nothing like a signal, but `vTaskSuspend` evicts a task another core is running:
it has that core yield before it leaves its critical section, so the task can't run again until
`vTaskResume`. That gives the glue Windows' `SuspendThread` and `ResumeThread`, which is what
`PalHijack` already mirrored. Reading the kernel turned up these details:

- With the scheduler suspended, every core's `vTaskSwitchContext` waits for the task lock, so
  the set of running tasks can't change. A task that isn't running then needs nothing more.
  For one that is, `PalFreeRTOS_SuspendTask` calls `vTaskSuspend`, resumes the scheduler so
  the other core can switch, waits, and suspends it again.
- `vTaskSuspend` marks the task as no longer running (`taskTASK_SCHEDULED_TO_YIELD`) as soon
  as it asks the other core to yield, and `eTaskGetState` reports a suspended task as
  suspended even while it runs. So the glue waits for `xTaskGetCurrentTaskHandleForCore` to
  change instead. The PendSV handler saves the task's registers before that changes, and the
  kernel's spinlocks order the two.
- Suspending a blocked task would take it off the list it's waiting on, and it would wake up
  early when resumed, so the glue only suspends a task that's running. Suspending an idle task
  would leave its core without anything to run, so the flush skips idle tasks.
- Two tasks doing this to each other at once would both end up suspended, each waiting for
  the other to resume it. A managed `Interlocked.MemoryBarrierProcessWide` can run during a
  GC's suspension, so a mutex makes them take turns.

`FlushProcessWriteBuffers`, which the GC's suspension uses as half of Dekker's algorithm, was a
`dmb` on the calling core. It now evicts and resumes whatever non-idle task each other core is
running, which runs that core through the kernel's spinlocks. `PalGetProcessCpuCount` and the
GC's processor counts report the cores the calling task can run on, read once in `PalInit`.
The glue no longer requires its affinity to name one core, and the sample stops pinning:
Main's task starts on core 0, since `rom_guard_lock` and `flash_guard_lock` only cover the
calling core, and lets go of the affinity before it starts the runtime. The timer task isn't
pinned either. A design that interrupts the other core with an SIO doorbell, like a Unix
signal, was dropped: it only works on the RP2350, and the hijack would run in an interrupt
handler, which can't take `malloc`'s lock for the thread's register copy.

A probe build passed every check three times with output identical to step 2's. Each run
stopped a thread on the other core in 2 or 3 of its 3 or 4 hijacks, and 9 to 11 of its 84
flushes switched out a task there. `Environment.ProcessorCount` is 2, so the thread pool keeps
a second worker: the run ends with 9 tasks instead of 8, and 124,456 bytes of `malloc` heap
free instead of 133,160 with the glue reporting one core. The final build passed every check
three times with output identical to step 2's. Static RAM grew 8 bytes and flash 1.4 KB.

**Multi-core, step 4 (2026-12-23): checks with both cores busy.** Three new checks each run two
threads that start at the same moment while Main waits, so the SMP scheduler puts them on
different cores. Each thread reads SIO's CPUID register (address 0xD0000000, read with
`Marshal.ReadInt32`) every 256 rounds, and a check fails if the two never covered both cores,
since it would prove nothing then.

- "locks on both cores": 20,000 rounds each of a `lock` around a plain increment. Every 2048
  rounds the holder sleeps a tick inside the lock, so the other thread stops spinning and waits
  on its event, and the other core has to wake it.
- "interlocked on both cores": 20,000 rounds each of `Interlocked.Increment` on an `int` and a
  `long`, and a compare-exchange loop on another `long`. The 32-bit ones are exclusive loads and
  stores, which the RP2350 turned out to honor between cores. The 64-bit ones go through
  `RhpLockCmpXchg64` to the glue's `__sync_val_compare_and_swap_8`, a critical section. The
  `long` counters start 1,000 below 2^32, so they carry into their high words partway through.
- "GC with both cores allocating": 20,000 rounds each of allocating a child node, 64 bytes of
  garbage and a node that points to the child, about 110 bytes in all, while checking the node
  that drops out of a 128-entry ring. GCs start on both cores, and the one that starts it usually has to
  stop the other thread running on the other core. The ring and the node references have to
  come through every GC intact, and the check requires at least 10 GCs.

A probe build ran each check twice and added controls: the same two threads without the lock
counted 21,193 and 20,647 of 40,000, and with plain increments 20,843 to 30,816, so the threads
really did overlap and the checks can fail. The locks check took 440 ms, the interlocked one
580 ms and the GC one 1.6 s, with 54 gen0 GCs (26 of them gen2). The final build passed every
check three times with identical output. Static RAM grew 32 bytes and flash 4.7 KB.

**Other fault kinds (2026-12-23): nothing left to turn into a managed exception.** The
last Phase 6 item was the faults besides null references, emulated double instructions and
stack overflows, which all went to the crash log. Linux sets the bar: NativeAOT there only
turns SIGSEGV and SIGFPE into managed exceptions (`unix/HardwareExceptions.cpp`), and a SIGSEGV
above 4 KB fails fast as an access violation. So the question was which other faults managed
code can raise on the M33 that it can't on Linux ARM32, and the answer is none.

- Division: the JIT's ARM32 target defines `USE_HELPERS_FOR_INT_DIV`, so any division by a
  non-constant goes to `Math.DivInt32`, `Math.DivInt64` and the rest, which check for zero and
  for `MinValue / -1` and throw themselves. The M33 doesn't trap on division either
  (`CCR.DIV_0_TRP` stays clear, so `sdiv` by zero gives 0).
- Alignment: Linux fixes up unaligned `LDRD` and `LDM` in the kernel, while the M33 always
  faults on them, and on unaligned `VLDR` and `VSTR`. But ILC's ARM32 code only uses
  multi-register loads and stores on the stack, block copies included, and it marks float and
  double accesses it can't prove aligned (`unaligned.` in IL, or a field at an odd offset) and
  moves them through integer registers. Unaligned single-register loads and stores work as
  long as `CCR.UNALIGN_TRP` is clear, and neither the Pico SDK nor the sample sets it. The
  sample's flash guard maps flash as normal memory, which allows them too.
- Null references in runtime helpers: an access to a null object's field in the write barrier
  or an interface dispatch stub becomes `NullReferenceException` once the runtime unwinds the
  helper through LR, which `PalFreeRTOS_HandleFault` passes along. The interface stub was
  already checked; the write barrier wasn't. ILC's linux-arm target only trusts accesses up
  to 2 KB past null to fault, and the locked bootrom covers 32 KB.

What's left ends the run the way it ends the process on Linux: an unaligned `Interlocked`
call, a float or double read through a plain pointer at an odd address, and any fault in
native code. Three checks went into the sample: "exceptions" now also divides `int.MinValue`
by -1 and a `long` by zero, "null references" stores a reference into a null object's field
(ILC passes the field's address straight to `RhpAssignRef`, without a null check), and the new
"unaligned access" check stores and loads an `int`, a `long`, a `float` and a `double` at odd
addresses. A probe build that set `CCR.UNALIGN_TRP` first ended in a HardFault with
`cfsr=01000000` (UNALIGNED) at the check's first store, so the check really does unaligned
accesses. The final build passed every check three times with identical output.

## Expected Challenges

### 1. ILC Target Configuration
ILC may not have a FreeRTOS target. May need to:
- Use `linux-arm` target and post-process the output
- Add a new ILC target for bare-metal
- Use the `-Os` or `--targetOS` ILC flags

### 2. Missing Symbols
ILC-generated code likely references symbols not in our runtime:
- `System.Private.CoreLib` internal calls
- GC allocation helpers with specific signatures
- Static constructor initialization
- Module initialization

### 3. CoreLib Dependency
NativeAOT requires `System.Private.CoreLib` compiled for the target. This is a large dependency that may need trimming for embedded.

### 4. Binary Size
The full runtime libraries are ~6-9 MB. For a Cortex-M4 with 1MB flash, aggressive linker garbage collection (`--gc-sections`) is essential. May also need:
- LTO (Link-Time Optimization)
- Custom stripped CoreLib
- Removal of unused GC features

### 5. Stack Size
FreeRTOS tasks have limited stack. NativeAOT managed code may use more stack than typical embedded C. Need to:
- Profile stack usage
- Configure adequate task stack size
- Enable FreeRTOS stack overflow detection

## Success Criteria

Phase 5 is complete when:

- [x] A minimal C# program is compiled with ILC for ARM32 bare-metal
- [x] The ILC output links successfully with the runtime libraries
- [x] The linked ELF binary runs on QEMU (or hardware) and reaches the managed entry point
- [x] The managed `Main()` method executes and returns
- [x] All undefined symbol references are resolved

## Stretch Goals

- [x] `Console.Write` or equivalent output via UART/semihosting
- [x] Object allocation (triggers `RhpNewFast`)
- [x] GC collection (triggers `RhpGcPoll`, write barriers)
- [x] Simple arithmetic and control flow in managed code

## Estimated Effort

This phase involves significant investigation and experimentation:
- **ILC investigation**: Understanding how to target bare-metal
- **Build integration**: Linker script, startup code, FreeRTOS integration
- **Symbol resolution**: Identifying and resolving all missing symbols
- **Debugging**: First-time bare-metal execution will require extensive debugging

---

Created: 2026-03-01
Status: Complete
