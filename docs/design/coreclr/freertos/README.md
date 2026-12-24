# FreeRTOS NativeAOT Support - Documentation Index

This document provides a roadmap to all FreeRTOS NativeAOT documentation.

## Quick Navigation

**Getting Started**: [Quick Start Guide](freertos-quickstart.md)
**Current Status**: [Implementation Status](freertos-nativeaot-status.md)
**Technical Details**: [PAL README](../../../../src/coreclr/nativeaot/Runtime/freertos/README.md)
**Architecture**: [Design Decisions](freertos-design-decisions.md)
**Packaging**: [Packaging Design](freertos-packaging.md)
**Contributing**: [Phase 4 Report](freertos-phase4-plan.md) | [Phase 5 Plan](freertos-phase5-plan.md)

---

## Project Overview

**FreeRTOS NativeAOT** enables .NET managed code to run on ARM Cortex-M microcontrollers using the FreeRTOS bare-metal RTOS. This brings C# language productivity to embedded systems development.

**Current Status**: C# runs on a Raspberry Pi Pico 2 under FreeRTOS: GC, exceptions, P/Invoke,
threads and `async`/`await` work (Phase 5 complete), hardware faults are handled the way
Linux handles them (Phase 6 complete), and managed threads run on both cores (Phase 7
complete).

---

## Documentation by Role

### For Users/Developers

If you want to **use** FreeRTOS NativeAOT in your project:

1. **Start here**: [Quick Start Guide](freertos-quickstart.md)
   - Prerequisites (toolchain, SDKs, hardware)
   - Building the runtime and the Pico 2 sample, and flashing it
   - What your own app needs
   - Troubleshooting

2. **Check status**: [Implementation Status](freertos-nativeaot-status.md)
   - What works today
   - Known limitations
   - Roadmap

3. **Get help**: File issues on [dotnet/runtime](https://github.com/dotnet/runtime/issues)
   - Use labels: `area-NativeAOT` + `os-freertos`

### For Contributors

If you want to **contribute** to FreeRTOS NativeAOT:

1. **Understand architecture**: [Design Decisions](freertos-design-decisions.md)
   - Cross-compilation strategy
   - Type system compatibility
   - PAL design
   - Lessons learned

2. **Review technical details**: [PAL README](../../../../src/coreclr/nativeaot/Runtime/freertos/README.md)
   - File descriptions
   - Architecture support
   - Integration patterns
   - Testing guidance

3. **Review Phase 4**: [Phase 4 Completion Report](freertos-phase4-plan.md)
   - Include-path shim approach
   - Cross-compilation fixes
   - Build results

4. **Review Phase 5**: [Phase 5 Plan](freertos-phase5-plan.md)
   - End-to-end linking with the Pico SDK
   - Running on the Pico 2
   - GC, exceptions and null references on the board

### For Maintainers

If you're **maintaining** FreeRTOS NativeAOT code:

1. **Architecture decisions**: [Design Decisions](freertos-design-decisions.md)
   - Rationale for design choices
   - Trade-offs considered
   - Alternatives evaluated

2. **Implementation status**: [Status Document](freertos-nativeaot-status.md)
   - What's complete in each phase
   - What's pending
   - Dependencies

3. **Technical reference**: [PAL README](../../../../src/coreclr/nativeaot/Runtime/freertos/README.md)
   - Current implementation details
   - Future extensibility
   - Common issues

---

## Documentation Files

### Core Documentation

| Document | Purpose | Audience |
|----------|---------|----------|
| **[freertos-nativeaot-status.md](freertos-nativeaot-status.md)** | Overall status, all 8 phases | Everyone |
| **[freertos-quickstart.md](freertos-quickstart.md)** | Practical getting started guide | Users/Developers |
| **[freertos-design-decisions.md](freertos-design-decisions.md)** | Architectural decisions and rationale | Contributors/Maintainers |
| **[freertos-packaging.md](freertos-packaging.md)** | How an app gets the runtime without this repo: packages, a board SDK, hardware libraries | Contributors/Maintainers |
| **[freertos-phase4-plan.md](freertos-phase4-plan.md)** | Phase 4 completion report | Contributors/Maintainers |
| **[freertos-phase5-plan.md](freertos-phase5-plan.md)** | Phase 5 plan, results and the decisions made on the way | Contributors |

### Source Code Documentation

| Location | Content |
|----------|---------|
| **[src/coreclr/nativeaot/Runtime/freertos/README.md](../../../../src/coreclr/nativeaot/Runtime/freertos/README.md)** | Technical PAL documentation |
| **[src/coreclr/nativeaot/Runtime/freertos/](../../../../src/coreclr/nativeaot/Runtime/freertos/)** | PAL implementation files |
| **[src/coreclr/nativeaot/freertos/pico2-hello/README.md](../../../../src/coreclr/nativeaot/freertos/pico2-hello/README.md)** | Pico 2 sample app: build, flash, crash log, bootrom rules |
| **[src/coreclr/nativeaot/freertos/host/](../../../../src/coreclr/nativeaot/freertos/host/)** | The generic C host every board builds around an app: the task that runs managed `Main`, the `malloc` lock and the HardFault handler |
| **[src/coreclr/nativeaot/freertos/pkg/](../../../../src/coreclr/nativeaot/freertos/pkg/)** | The projects that lay out and pack the FreeRTOS ILC and runtime packages |

---

## Phase Summary

### ✅ Phase 1: Build System Configuration (COMPLETE)
**Status**: Fully working
**Summary**: CMake configuration for FreeRTOS target, cross-compilation setup

**Key Files**:
- `eng/native/functions.cmake`
- `eng/native/configurecompiler.cmake`
- `src/coreclr/CMakeLists.txt`

**Documentation**: See [Status - Phase 1](freertos-nativeaot-status.md#phase-1-build-system-configuration--complete)

---

### ✅ Phase 2: Core Type System (COMPLETE)
**Status**: Fully working
**Summary**: ARM32 CONTEXT structure, FreeRTOS PAL headers, basic type definitions

**Key Files**:
- `src/coreclr/pal/inc/pal.h` - ARM32 CONTEXT
- `src/coreclr/nativeaot/Runtime/freertos/PalFreeRTOS.h`
- `src/coreclr/nativeaot/Runtime/freertos/NativeContext.h`

**Documentation**: See [Status - Phase 2](freertos-nativeaot-status.md#phase-2-core-type-system--complete)

---

### ✅ Phase 3: PAL Implementation (COMPLETE)
**Status**: Fully working - 74/77 files compile
**Summary**: Platform abstraction layer, type compatibility, component exclusions

**Key Achievements**:
- ✅ Cross-compilation Windows → ARM32 working
- ✅ ARM32 type system compatibility solved
- ✅ pthread stubs for bare-metal
- ✅ Interlocked operations working
- ✅ StressLog disabled for bare-metal
- ✅ All C/C++ runtime files compile
- ✅ 4 static libraries generated

**Key Files Modified**: 60+ files (see [Status - Phase 3](freertos-nativeaot-status.md#phase-3-pal-implementation--complete))

**Documentation**:
- [Status - Phase 3](freertos-nativeaot-status.md#phase-3-pal-implementation--complete)
- [Design Decisions](freertos-design-decisions.md)
- [PAL README](../../../../src/coreclr/nativeaot/Runtime/freertos/README.md)

**Build Output**:
- `libRuntime.WorkstationGC.a`
- `libRuntime.ServerGC.a`
- `libstandalonegc-disabled.a`
- `libstandalonegc-enabled.a`

---

### ✅ Phase 4: Assembly Helpers (COMPLETE)
**Status**: Fully working - all 9 assembly files compile and link
**Summary**: Reused existing ARM assembly files via include-path shims instead of file duplication

**Key Achievement**: Fixed cross-compilation infrastructure so existing assembly files work unchanged for FreeRTOS:
- Include-path shim for assembly macros (emulated TLS, no PLT, GLOBAL_LABEL fix)
- AsmOffsets.inc cross-compilation fix (`-UHOST_64BIT`; removed in Phase 5 once HOST was configured correctly)
- FPU flags added to ASM compilation
- GLOBAL_LABEL macro override for GAS compatibility
- Emulated TLS via `RhpGetThread()` for bare-metal

**Documentation**: [Phase 4 Completion Report](freertos-phase4-plan.md)

---

### Phase 5: End-to-End Linking (COMPLETE)
**Status**: Runs on a Raspberry Pi Pico 2 (RP2350, Cortex-M33)
**Summary**: The Pico 2 sample (`src/coreclr/nativeaot/freertos/pico2-hello/`) links an ILC-compiled C# app with the runtime libraries, the Pico SDK and FreeRTOS. Startup, allocation, GC, managed exceptions, `NullReferenceException`, double math (emulated, since the M33's FPU is single precision only), `Console.WriteLine`, `Console.ReadLine` and P/Invoke into C (blinking the LED) are verified on the board.

**Documentation**: [Phase 5 Plan](freertos-phase5-plan.md), [Pico 2 sample](../../../../src/coreclr/nativeaot/freertos/pico2-hello/README.md)

---

### Phase 6: Hardware Exception Support (COMPLETE)
**Status**: Stack walking, managed exceptions, null references, double precision instructions and stack overflow detection work
**Summary**: Stack walking reuses the Unix code manager with bare-metal llvm-libunwind. Faults in managed code reach the runtime through `PalFreeRTOS_HandleFault`, called from the app's HardFault handler. A stack overflow hits the M33's per-task stack limit (PSPLIM) and ends the run with the task's name in the crash log. Null references are the only faults that become managed exceptions, as on Linux: ILC's ARM32 code divides through CoreLib helpers that throw for themselves, and the M33 handles the unaligned loads and stores ILC emits. Any other fault ends the run.

**Documentation**: [Phase 5 Plan](freertos-phase5-plan.md), Step 7

---

### Phase 7: Threading Integration (COMPLETE)
**Status**: `Thread.Start`, `lock`, `Join`, `Thread.Priority`, `Interlocked`, the thread pool, timers and `async`/`await` work on the Pico 2, with managed threads on both of its cores, and a GC stops threads that are busy in managed code on either core
**Summary**: Each managed thread is a FreeRTOS task, which detaches from the runtime and gets deleted (by the timer task, so its stack comes back right away) when the thread returns. The runtime's locks are FreeRTOS recursive mutexes. For a GC, the runtime reads a busy thread's saved registers and redirects it or hijacks its return address, then blocks until that thread has run, even if it's a lower priority task. A thread running on the other core gets switched out first with `vTaskSuspend`. Each thread takes about 9 KB of RAM on the Pico 2, which leaves room for about thirteen more after the sample's checks.

**Documentation**: [Phase 5 Plan](freertos-phase5-plan.md), Step 7

---

### ⏳ Phase 8: Testing and Validation (PENDING)
**Status**: Not started
**Summary**: Comprehensive testing on real hardware, validation, benchmarking

---

## Quick Reference

### Build Commands

The first-time configure steps are in the [Quick Start Guide](freertos-quickstart.md). After
that:

```bash
# Rebuild the runtime libraries
# (they land in artifacts/obj/coreclr/freertos.arm.Debug/nativeaot/Runtime/Full/)
ninja -C artifacts/obj/coreclr/freertos.arm.Debug nativeaot/all

# Rebuild the Pico 2 sample, including the C# app
ninja -C artifacts/obj/pico2-hello
```

### CMake Defines

```cmake
CLR_CMAKE_TARGET_FREERTOS=1       # Enable FreeRTOS target
TARGET_FREERTOS=1                 # Preprocessor define
FEATURE_NATIVEAOT_FREERTOS=1      # Feature flag
NO_STRESS_LOG=1                   # Disable StressLog
```

### Testing Commands

```bash
# Flash the Pico 2 sample (hold BOOTSEL while plugging in the first time)
picotool load -x artifacts/obj/pico2-hello/pico2_hello.uf2

# Read the crash log after a run (the board is back in BOOTSEL)
picotool save -r 0x103ff000 0x10400000 crash_log.bin

# Debug with a probe: OpenOCD with -f interface/cmsis-dap.cfg -f target/rp2350.cfg, then
arm-none-eabi-gdb artifacts/obj/pico2-hello/pico2_hello.elf
(gdb) target remote localhost:3333
```

### Key Directories

```
dotnet/runtime/
|-- docs/design/coreclr/freertos/
|   |-- README.md                         # This index
|   |-- freertos-nativeaot-status.md      # Status and roadmap
|   |-- freertos-quickstart.md            # Getting started
|   |-- freertos-design-decisions.md      # Architecture
|   |-- freertos-phase4-plan.md           # Phase 4 completion report
|   `-- freertos-phase5-plan.md           # Phase 5 plan and results
|
|-- eng/common/cross/
|   `-- toolchain.freertos-windows.cmake  # arm-none-eabi toolchain and CPU flags
|
|-- src/coreclr/nativeaot/Runtime/
|   |-- freertos/                         # FreeRTOS PAL
|   |   |-- README.md                     # PAL documentation
|   |   |-- PalFreeRTOS.h                 # Glue interface (runtime <-> FreeRTOS)
|   |   |-- PalFreeRTOSGlue.c             # Glue, compiled by the app
|   |   |-- PalFreeRTOS.cpp               # Runtime PAL, PalFreeRTOS_HandleFault
|   |   |-- SystemNativeFreeRTOS.cpp      # System.Native imports
|   |   |-- VfpDoubleEmulation.cpp        # Double precision instructions in software
|   |   |-- NativeContext.h               # NATIVE_CONTEXT, for GC suspension
|   |   |-- asmmacros.inc                 # Assembly macro overrides (Phase 4)
|   |   `-- unixasmmacros.inc             # Include-path shim (Phase 4)
|   `-- CMakeLists.txt                    # Build configuration
|
|-- src/coreclr/gc/freertos/
|   `-- gcenv.freertos.cpp                # GC OS layer over the app's GC heap
|
|-- src/coreclr/nativeaot/freertos/pico2-hello/
|   |-- README.md                         # Build, flash, crash log, bootrom rules
|   `-- App/                              # The C# app
|
|-- src/native/minipal/                   # Mini-PAL (FreeRTOS branches)
|
`-- artifacts/
    `-- obj/coreclr/freertos.arm.Debug/   # Build output
        `-- nativeaot/Runtime/Full/
            |-- libRuntime.WorkstationGC.a
            |-- libRuntime.ServerGC.a
            `-- ...
```

---

## External Resources

### ARM Architecture
- [ARM Developer Documentation](https://developer.arm.com/documentation/)
- [AAPCS - Procedure Call Standard](https://github.com/ARM-software/abi-aa/blob/main/aapcs32/aapcs32.rst)
- [Cortex-M Programming Guide](https://developer.arm.com/documentation/den0042/latest/)

### FreeRTOS
- [FreeRTOS Official Site](https://www.freertos.org/)
- [FreeRTOS Documentation](https://www.freertos.org/Documentation/)
- [FreeRTOS API Reference](https://www.freertos.org/a00106.html)
- [FreeRTOS GitHub](https://github.com/FreeRTOS/FreeRTOS)

### NativeAOT
- [NativeAOT Overview](https://learn.microsoft.com/dotnet/core/deploying/native-aot/)
- [Book of the Runtime](https://github.com/dotnet/runtime/tree/main/docs/design/coreclr/botr)
- [GC Documentation](https://github.com/dotnet/runtime/blob/main/docs/design/coreclr/botr/garbage-collection.md)

### Tools
- [ARM GNU Toolchain](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads)
- [OpenOCD](https://openocd.org/)
- [QEMU](https://www.qemu.org/)

---

## Getting Help

### Issues and Bugs
File issues on [dotnet/runtime GitHub](https://github.com/dotnet/runtime/issues):
- Use labels: `area-NativeAOT` + `os-freertos`
- Provide: board type, toolchain version, build output, error messages

### Questions and Discussion
- [GitHub Discussions](https://github.com/dotnet/runtime/discussions)
- [.NET Discord](https://aka.ms/dotnet-discord) - #nativeaot channel

### Contributing
See [Contributing Guide](https://github.com/dotnet/runtime/blob/main/CONTRIBUTING.md)

---

## Contact

For questions about FreeRTOS NativeAOT support, file an issue on dotnet/runtime with the `area-NativeAOT` and `os-freertos` labels.

---

**Last Updated**: 2026-12-23
**Current Phase**: Phases 5, 6 and 7 Complete
