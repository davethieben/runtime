# FreeRTOS NativeAOT Quick Start Guide

How to build the NativeAOT runtime for FreeRTOS and run C# on a Raspberry Pi Pico 2. The Pico 2
sample (`src/coreclr/nativeaot/freertos/pico2-hello/`) is the tested setup and the starting
point for your own app. Its [README](../../../../src/coreclr/nativeaot/freertos/pico2-hello/README.md)
has the details this guide skips: build options, the crash log, debugging, and why each piece
is there.

## Prerequisites

### Hardware

A Raspberry Pi Pico 2 (RP2350), the only board this has run on. Other ARMv8-M Mainline cores
(Cortex-M33 and friends) should be close, with their own startup code and fault handling.
ARMv6-M parts (RP2040, Cortex-M0+) can't run ILC's Thumb-2 code, and ARMv7-M parts (Cortex-M4,
M7) don't build: the runtime's FreeRTOS glue only knows where the ARMv8-M ports save a task's
registers, which GC suspension needs.

### Software

- **ARM GNU Toolchain** (`arm-none-eabi-gcc`), tested with 13.3, on `PATH`
- **CMake** 3.20 or later and **Ninja**
- **.NET SDK** matching the repo's `global.json`, with `dotnet` on `PATH`. The sample build
  compiles ILC from this repo the first time and runs it on the C# app.
- **Pico SDK** 2.x, with `PICO_SDK_PATH` pointing at it (tested with 2.3.0)
- **Raspberry Pi's FreeRTOS kernel fork** (`https://github.com/raspberrypi/FreeRTOS-Kernel`),
  with `FREERTOS_KERNEL_PATH` pointing at it. Upstream FreeRTOS has no RP2350 port.
- **picotool**, to flash the board and read the crash log

Everything so far has been built on Windows, with the toolchain file
`eng/common/cross/toolchain.freertos-windows.cmake`.

## Step 1: Build the runtime

From the repo root, configure once:

```bash
cmake -G Ninja -S src/coreclr -B artifacts/obj/coreclr/freertos.arm.Debug \
  -DCLR_CMAKE_HOST_ARCH=arm -DCLR_CMAKE_TARGET_OS=freertos -DCLR_CMAKE_TARGET_ARCH=arm \
  "-DCMAKE_TOOLCHAIN_FILE=$PWD/eng/common/cross/toolchain.freertos-windows.cmake" \
  -DCMAKE_BUILD_TYPE=Debug -DCLI_CMAKE_FALLBACK_OS=freertos \
  -DCLR_CMAKE_PGO_INSTRUMENT=0 -DCLR_CMAKE_PGO_OPTIMIZE=0 -DCLR_DOTNET_RID=freertos-arm
```

The toolchain path has to be absolute: CMake looks for a relative one in the build and source
folders, not the current one. `$PWD` gives that in bash and PowerShell, as long as the argument
is in double quotes (PowerShell doesn't expand variables in an unquoted argument that starts
with `-`). In PowerShell, continue lines with a backtick instead of a backslash.

Then build, and run just this line again after changing the runtime:

```bash
ninja -C artifacts/obj/coreclr/freertos.arm.Debug nativeaot/all
```

The libraries end up in `artifacts/obj/coreclr/freertos.arm.Debug/nativeaot/Runtime/Full/`
(`libRuntime.WorkstationGC.a` and friends), where the sample takes them from. For an optimized
runtime, configure a `freertos.arm.Release` folder with `-DCMAKE_BUILD_TYPE=Release` and point
the sample's `NATIVEAOT_LIB_DIR` at it. The sample passes on both; Release makes the image
about 400 KB smaller and leaves about 2 KB more `malloc` heap.

`build.cmd` knows `-os freertos` too, but `build-runtime.cmd` insists on Visual Studio 2022,
so configuring with CMake directly is what's been tested.

## Step 2: Build the Pico 2 sample

```bash
export PICO_SDK_PATH=<path to pico-sdk>
export FREERTOS_KERNEL_PATH=<path to FreeRTOS-Kernel>
cmake -G Ninja -S src/coreclr/nativeaot/freertos/pico2-hello -B artifacts/obj/pico2-hello
ninja -C artifacts/obj/pico2-hello
```

In PowerShell, set the variables with `$env:PICO_SDK_PATH = "<path to pico-sdk>"` and so on.
The first build compiles ILC and CoreLib from this repo, which takes a few more minutes; the
JIT comes from the SDK's ILC package, so it doesn't need a native toolchain. Every build lays
out the FreeRTOS ILC package from this repo's ILC and the FreeRTOS runtime package from the
runtime build (see [the packaging design](freertos-packaging.md)), runs ILC on the C# app in
`App/` when it, ILC or CoreLib changed (about a minute), then links it with the package's
runtime libraries, the Pico SDK and FreeRTOS into `artifacts/obj/pico2-hello/pico2_hello.uf2`.

## Step 3: Flash and run

Hold BOOTSEL while plugging the board in, then:

```bash
picotool load -x artifacts/obj/pico2-hello/pico2_hello.uf2
```

Open the board's USB serial port in a serial terminal within 15 seconds (the baud rate
doesn't matter). A passing run prints a line per check, blinks the LED, asks you to type a
line, and ends with `managed Main returned 42`. When the app ends it reboots into BOOTSEL, so
the next `picotool load -x` works without touching the board.

## Step 4: Change the C# app

Edit `App/Program.cs`, run `ninja -C artifacts/obj/pico2-hello` again (it reruns ILC and
relinks), and flash as in step 3. After changing the runtime, run the `ninja ... nativeaot/all`
line from step 1 first. Changes to ILC and CoreLib get picked up on their own.

## Your own app

There's no `dotnet publish` for FreeRTOS. ILC has no FreeRTOS target, so the sample compiles
the app for linux-arm and links ILC's object into a Pico SDK project. The
[packaging design](freertos-packaging.md) describes where that's headed: packages and an MSBuild
SDK, so an app doesn't need this repo. For now, copy the sample and keep these parts. A copy
outside the repo builds against the two packages, unpacked, through `NATIVEAOT_ILC_DIR` and
`NATIVEAOT_RUNTIME_DIR` (see the
[sample's README](../../../../src/coreclr/nativeaot/freertos/pico2-hello/README.md#build)).

- **`CMakeLists.txt`**: lays out the ILC and runtime packages (`../pkg`) or uses unpacked
  ones, runs ILC (`App.csproj`'s
  `IlcObject` target), swaps the object's ARM attributes for ones the linker accepts
  (`cpu_attributes.c`), compiles the runtime's FreeRTOS glue and the C host (the package's
  `glue/` and `host/` folders) against the app's `FreeRTOSConfig.h`, and links the package's
  runtime libraries and bootstrapper.
- **`FreeRTOSConfig.h`**: the glue checks what it needs with `#error`. The list is in the
  [PAL README](../../../../src/coreclr/nativeaot/Runtime/freertos/README.md#freertosconfigh-requirements).
- **`main.c`**: starts the Pico SDK's stdio and hands over to the C host, which runs managed
  `Main` (the bootstrapper's `main`, renamed) in a FreeRTOS task with a 16 KB stack and makes
  newlib's `malloc` lock suspend the scheduler, which FreeRTOS's heap_3 needs. The host calls
  back into `main.c` (`nativeaot_board_before_main`) on that task, which starts on core 0, to
  lock core 0 out of the bootrom and flash. Then the task runs on either core, and so do the
  runtime's threads. `main.c` locks core 1 the same way when core 1 starts.
- **`fault_handler.c` and `rom_guard.c`**: the host's HardFault handler turns null
  dereferences into `NullReferenceException` and has the runtime emulate the double precision
  instructions the M33 doesn't have. Null dereferences only fault because `rom_guard.c` locks
  the cores out of the bootrom at address 0, which is specific to the RP2350. `fault_handler.c`
  handles the faults the host passes on, and logs stack overflows.
- **`flash_guard.c`**: makes flash read-only with the MPU. ILC keeps method tables and
  string literals in flash, and the RP2350 drops writes to flash without any error, so
  without the guard a write to one (such as a `lock` on a literal) would go unnoticed.
- **`App/App.csproj`**: `DirectPInvoke` for each library name you `[DllImport]`, and the
  thread pool's hill climbing off, since the workers it adds mostly cost RAM. It imports the
  ILC package's props file from `FreeRTOSIlcDir`, so the SDK runs this repo's ILC, and passes
  that ILC `--readonly-method-tables` and `--readonly-string-literals` with dehydration off,
  which keeps about 64 KB of method tables and 45 KB of string literals in flash instead of
  RAM. And it imports the runtime package's props file from `FreeRTOSRuntimeDir`, so ILC uses
  the package's CoreLib. `CMakeLists.txt` passes both folders.
- **`App/.globalconfig`**: makes CA2002 a build error, so a `lock` on a string fails the
  build instead of faulting on the board (see limitation 6).

## Current Limitations

What works on the Pico 2: startup, allocation, GC, managed exceptions,
`NullReferenceException`, double math, `Console.WriteLine` and `Console.ReadLine`, P/Invoke
into C, threads (`Thread.Start`, `lock`, `Join`, and a GC stopping threads that are busy in
managed code), the thread pool, timers, and `async`/`await`. What doesn't yet, or not well:

1. **Double precision math is slow**: the Cortex-M33 FPU is single precision only, so each
   double instruction faults and is emulated (about 2 us); prefer `float` in hot code.
   Subnormals flush to zero unless you build with `-DPICO_DEFAULT_DOUBLE_IMPL=compiler`
2. **Faults**: only null dereferences become managed exceptions. A stack overflow ends the
   run, like it ends a .NET process, with the task's name in the crash log.
   `RuntimeHelpers.EnsureSufficientExecutionStack` keeps half of a small stack in reserve, so
   code that recurses while it passes (Regex, System.Text.Json) gets half the stack
3. **Files and terminals**: there's no file system, and `Console` isn't a terminal, so typed
   input isn't echoed and `Console.ReadKey` throws
4. **Stack traces are slow to format**: frames name their methods, but each one takes about
   10 ms to look up, since the lookup scans ILC's table instead of copying it into the small
   GC heap. The metadata costs about 140 KB of flash; `StackTraceSupport=false` drops it, and
   frames then print as offsets (the Pico 2 sample's README shows how to get source lines)
5. **P/Invoke needs `DirectPInvoke`**: list each library name you `[DllImport]` under
   `DirectPInvoke` so the calls link directly; there's no `dlopen` for run-time binding.
   SDK functions that are `static inline` need a C wrapper (the Pico 2 sample's
   `app_gpio.c`)
6. **Don't lock on a string literal**: literals are in flash, so `lock ("name")` faults.
   Lock on a dedicated object (or `System.Threading.Lock`) instead. Strings built at run time
   would work, but CA2002, which `App/.globalconfig` makes a build error, can't tell them
   apart from literals and rejects a `lock` or `Monitor.Enter` on anything typed as `string`.
   It doesn't catch a literal stored as `object` or a lock inside a library

See [FreeRTOS NativeAOT Status](freertos-nativeaot-status.md) for the roadmap.

## Troubleshooting

**The run ended and the output is gone.** Read the crash log from BOOTSEL with
`picotool save -r 0x103ff000 0x10400000 crash_log.bin`. It has everything the app printed.

**It crashes at startup in a way that makes no sense.** A `picotool load` that failed partway
can leave a half-written image. Load it again; `picotool load -v` also checks what was written.

**`#error` from `PalFreeRTOSGlue.c`.** Your `FreeRTOSConfig.h` is missing something the
runtime needs; the message says what.

**`OutOfMemoryException`.** Managed objects come from the GC heap (`NATIVEAOT_GC_HEAP_SIZE`, a
CMake option of the sample). Runtime data and thread stacks (8 KB each by default) come from
`malloc`, which has about 223 KB in the sample. Each thread, including the thread pool's, takes
about 9 KB of it, and the first `Marshal.GetFunctionPointerForDelegate` takes 8 KB (see "RAM"
in the sample's README).

**`stack overflow in task 'managed'` in the crash log.** Managed `Main`'s task has 16 KB
unless the build defines `NATIVEAOT_MAIN_TASK_STACK_SIZE` (see the C host's
`nativeaot_host.h`). Threads get `NATIVEAOT_TASK_STACK_SIZE` unless
they ask for a size.

## Resources

- [Pico 2 sample README](../../../../src/coreclr/nativeaot/freertos/pico2-hello/README.md)
- [FreeRTOS PAL README](../../../../src/coreclr/nativeaot/Runtime/freertos/README.md)
- [FreeRTOS NativeAOT Status](freertos-nativeaot-status.md)
- [FreeRTOS Documentation](https://www.freertos.org/Documentation/)
- [NativeAOT Compilation](https://learn.microsoft.com/dotnet/core/deploying/native-aot/)

## Getting Help

File issues on [dotnet/runtime GitHub](https://github.com/dotnet/runtime/issues) with the
`area-NativeAOT` and `os-freertos` labels.

---

Last Updated: 2026-12-23
Status: Phases 5, 6 and 7 Complete
