# FreeRTOS NativeAOT Packaging

## Goal

A developer should be able to build a FreeRTOS app with the stock .NET SDK and a few NuGet
packages, without cloning or building this repo. Today the Pico 2 sample only builds inside
the repo. This document describes the packages that get there, what each one holds, and the
order to build them in. The first two steps, the runtime package and the ILC package, are
done, and a copy of the sample outside the repo builds from them. The generic half of the C
host has also moved out of the sample and into the runtime package. The board SDK,
`Pico2.Sdk`, is done in its own repo: `dotnet new pico2` creates an app, and `dotnet build`
builds it from the packages. The hardware library, `Pico2.Hardware`, has started in the same
repo with GPIO.

## What an app takes from this repo

The Pico 2 sample needs four things that the stock SDK doesn't have:

1. ILC built from this repo, because only this repo's ILC has `--readonly-method-tables` and
   `--readonly-string-literals`, which keep method tables and string literals in flash. Its
   JIT still comes from the SDK's ILC package.
2. NativeAOT's CoreLib, with TypeLoader, Reflection.Execution and StackTraceMetadata, built
   for linux-arm against the FreeRTOS runtime's `AsmOffsets.cs`, the offsets of the runtime
   structures CoreLib shares with the runtime.
3. The runtime's static libraries and bootstrapper object, built with the FreeRTOS toolchain
   file.
4. The C host around them. Its generic half starts the scheduler, runs managed `Main` in a
   task, guards `malloc` and handles HardFaults. The board's half has the flash and ROM
   guards, the crash log, `FreeRTOSConfig.h`, and the Pico SDK CMake project.

Everything else already comes from the stock SDK: the C# compiler, MSBuild, and the framework
libraries, which come from the SDK's linux-arm runtime pack because ILC compiles FreeRTOS apps
for linux-arm.

## Packages, not a custom SDK

The stock SDK already lets a project swap in its own compiler and CoreLib through
`IlcToolsPath` and `IlcSdkPath`, and the sample did that with repo paths before the packages
existed. So the plan is to ship those files in NuGet packages and point the same properties
into them. A
custom .NET SDK would mean redistributing dotnet.exe, MSBuild and Roslyn just to change two
folders, and rebuilding it for every SDK servicing release.

The pieces split by where they're built:

| Deliverable | Built from | Holds |
|-------------|------------|-------|
| Runtime package, `NativeAOT.Runtime.freertos-arm` | this repo | CoreLib, the runtime's static libraries and bootstrapper, the glue and generic C host source |
| ILC package, `NativeAOT.ILCompiler.freertos.<host RID>` | this repo | ILC, and the JIT and JIT interface it uses |
| Board SDK (`Pico2.Sdk`), templates, hardware library | a separate repo | the board's half of the C host, the MSBuild logic that turns an app into a `.uf2`, Pico SDK wrappers |

That split keeps this fork something that could go upstream, because nothing Pico specific
has to live in it.

## The runtime package

### Layout

```
NativeAOT.Runtime.freertos-arm.<version>.nupkg
  build/NativeAOT.Runtime.freertos-arm.props
  sdk/System.Private.CoreLib.dll
  sdk/System.Private.TypeLoader.dll
  sdk/System.Private.Reflection.Execution.dll
  sdk/System.Private.StackTraceMetadata.dll
  sdk/libRuntime.WorkstationGC.a
  sdk/libstandalonegc-disabled.a
  sdk/libaotminipal.a
  sdk/libstdc++compat.a
  sdk/libbootstrapper.o
  glue/PalFreeRTOSGlue.c
  glue/PalFreeRTOS.h
  host/nativeaot_host.h
  host/managed_main.cpp
  host/hardfault.c
```

The `sdk/` folder mirrors the `aotsdk` folder that the repo's build stages the official
NativeAOT pack in. ILC loads every DLL in `IlcSdkPath` as one of CoreLib's assemblies, and the
native build links the libraries and the bootstrapper. The props file sets `IlcSdkPath` to
`sdk/`, and `FreeRTOSRuntimeDir` to the package's root so a native build can find the rest.
NuGet imports the props file for a `PackageReference`. A build that uses an unpacked package
folder imports it by hand, which is what the Pico 2 sample does.

The libraries and the bootstrapper ship prebuilt, because they only depend on the CPU. The
glue ships as source, because it's the one part of the runtime that calls FreeRTOS, so it has
to compile against the app's `FreeRTOSConfig.h`. The generic C host in `host/` (see
[below](#the-c-host)) calls FreeRTOS too, so it ships as source for the same reason. On FreeRTOS the runtime build renames the
bootstrapper's `main` to `nativeaot_main`, because the board's startup code calls the app's
own `main`, which has to start the scheduler before any managed code runs. It also compiles
the bootstrapper without position-independent code, because PIC would move the bootstrapper's
function table and GOT entries from flash into RAM.

The package leaves out what a FreeRTOS app can't use or doesn't need. It leaves out the
server GC, which nothing has tried on FreeRTOS, and the pieces for shared libraries and a
standalone GC, which need a dynamic loader. It also leaves out CoreLib's PDBs, because ILC's
output is the same without them.

The package ID ends in `freertos-arm`, the RID the runtime build uses (`CLR_DOTNET_RID`). For
now that RID means ARMv8-M Mainline with a single precision FPU and the hard-float ABI,
because the toolchain file compiles for `-mcpu=cortex-m33`. A board with another core, such
as a Cortex-M7 with a double precision FPU, would need its own runtime build and package, and
the RID would have to tell them apart.

### Building it

The project is `src/coreclr/nativeaot/freertos/pkg/NativeAOT.Runtime.freertos-arm.csproj`.
`NativeAotLibDir` is the FreeRTOS runtime's CMake build folder:

```bash
# Lays the package out in pkg/obj/NativeAOT.Runtime.freertos-arm/layout (or LayoutDir)
dotnet build src/coreclr/nativeaot/freertos/pkg/NativeAOT.Runtime.freertos-arm.csproj -p:NativeAotLibDir=<runtime build folder>
# Also writes artifacts/freertos-packages/NativeAOT.Runtime.freertos-arm.0.1.0-dev.nupkg
dotnet pack src/coreclr/nativeaot/freertos/pkg/NativeAOT.Runtime.freertos-arm.csproj -p:NativeAotLibDir=<runtime build folder>
```

The project builds CoreLib into its own artifacts folder, `artifacts/freertos-corelib`,
because that CoreLib has the FreeRTOS runtime's offsets and shouldn't replace a real
linux-arm one. It gets the native files from the runtime build's install rules
(`cmake --install <build> --component nativeaot`), the way the official packs get them,
since the bootstrapper's name in the build folder depends on the CMake generator. The
`.nupkg` is about 2.2 MB, most of it CoreLib.

### How the Pico 2 sample uses it

The sample always builds against a package folder. By default its CMake build lays one out in
the build folder from `NATIVEAOT_LIB_DIR` on every build, so the inner loop stays a single
`ninja`. That step rebuilds CoreLib when its source or `AsmOffsets.cs` changed, takes about
8 s when nothing did, and only touches files that changed, so ILC and the link only rerun when
something did. With `NATIVEAOT_RUNTIME_DIR` set to an unpacked `.nupkg`, the sample uses that
folder instead and never touches the runtime build or builds CoreLib.

The default mode doesn't go through a `.nupkg` on purpose. NuGet never extracts a version
again once it's in the cache, so every runtime rebuild would need a new version number or a
cache purge, and the CMake build would also have to find out where NuGet extracted it. A
folder holds the same files and the same props file without any of that.

Both modes were checked on 2026-12-23. They produce the same image, whose code and data
sections match the image from before the package byte for byte; only the bootstrapper's debug
info and the position of one small section changed. That image passed every check on the
board three times. A scratch project with a `PackageReference` to the `.nupkg` restored it,
and its `IlcSdkPath` pointed into the package.

### The C host

The generic half of the C host lives in `src/coreclr/nativeaot/freertos/host` and ships in the
runtime package's `host/` folder. It's the code every FreeRTOS app on an ARMv8-M Mainline core
needs, and it doesn't contain any chip or board code. `managed_main.cpp` creates the task
that runs managed `Main` (through the bootstrapper's renamed `nativeaot_main`) and starts the
scheduler. It also has newlib's `__malloc_lock`, which suspends the scheduler so heap_3 and
the runtime can share one heap. `hardfault.c` is the HardFault handler. It catches stack
overflows (PSPLIM), passes precise bus faults to `PalFreeRTOS_HandleFault` and undefined
instructions to `PalFreeRTOS_EmulateDoubleInstruction`, and hands everything else to the
board.

The board calls `nativeaot_host_start` from its `main` and puts `nativeaot_host_hardfault` in
its vector table. It defines three hooks in return, all declared in `nativeaot_host.h`.
`nativeaot_board_before_main` runs on `Main`'s task before managed code does, so the board can
make reads near address 0 fault on that core. With more than one core, the host pins the task
to core 0 until that hook returns, and locking down the other cores is up to the board. With
one core, the host creates the task without any affinity; that branch compiles, but it hasn't
run on a board. `nativeaot_board_handle_fault` gets the faults the runtime didn't handle, and
it returns only if it fixed the cause. `nativeaot_board_stack_overflow` reports a stack
overflow and doesn't return. Main's stack is 16 KB unless the app's build defines
`NATIVEAOT_MAIN_TASK_STACK_SIZE`.

The host lives in this repo, next to the glue it calls, instead of in the board SDK's repo,
because it doesn't hold anything Pico specific and every board needs the same code. The
Pico 2 sample's board half (`main.c` and `fault_handler.c` for the hooks, plus the guards,
the crash log and `stdin`) and its app code live in `pico2-hello`, and Pico2.Sdk has copies of
both (see [The board SDK](#the-board-sdk-separate-repo)).

The split was checked on 2026-12-24. The image's code grew by 32 bytes, and it passed every
check on the board three times with the same log as before. Typing `overflow` at its prompt
still ended in `HardFault: stack overflow in task 'managed'`.

## The ILC package

### Layout

```
NativeAOT.ILCompiler.freertos.win-x64.<version>.nupkg
  build/NativeAOT.ILCompiler.freertos.win-x64.props
  tools/ilc.exe
  tools/ilc.dll
  tools/ilc.deps.json
  tools/ilc.runtimeconfig.json
  tools/ILCompiler.Compiler.dll
  tools/ILCompiler.DependencyAnalysisFramework.dll
  tools/ILCompiler.MetadataTransform.dll
  tools/ILCompiler.RyuJit.dll
  tools/ILCompiler.TypeSystem.dll
  tools/Microsoft.DiaSymReader.dll
  tools/System.CommandLine.dll
  tools/jitinterface_x64.dll
  tools/clrjit_universal_arm_x64.dll
```

The `tools/` folder mirrors the one in the SDK's ILC host package, and the props file sets
`IlcToolsPath` to it. The SDK's NativeAOT targets still come from the SDK's own
`Microsoft.DotNet.ILCompiler` package, and they run `$(IlcToolsPath)ilc`, which here is the
launcher for a framework-dependent `ilc.dll` built from this repo. The official host package
carries an ILC compiled with NativeAOT itself instead, which would need a native toolchain for
each host to build. A framework-dependent ILC is fine, because only the build machine runs it,
but that machine needs the .NET 10 runtime, which comes with the .NET 10 SDK.

ILC's own assemblies are portable, but the launcher, the JIT and the JIT interface are native
code, so there's one package per host, and its ID ends with the host's RID as the SDK spells
it (`NETCoreSdkPortableRuntimeIdentifier`). The JIT and the JIT interface are copied from the
SDK's ILC host package (`runtime.<host RID>.Microsoft.DotNet.ILCompiler`, at the SDK's bundled
runtime version). The JIT interface checks that the JIT agrees with it on the JIT interface,
but nothing checks that this repo's ILC does. ILC and the JIT interface stay in agreement
because servicing releases don't change the JIT interface, so any 10.0 host package works.
The package only carries the ARM JIT, since FreeRTOS apps don't need the others, and it leaves
out ILC's PDBs. It's about 2.0 MB.

The SDK honors a `PackageReference` that overrides the official ILC package
(`src/coreclr/nativeaot/docs/compiling.md`), but giving the fork's ILC its own package ID and
setting `IlcToolsPath` from a props file, the way the runtime package sets `IlcSdkPath`, keeps
it from ever getting mixed up with an official package on a shared feed.

The read-only options and turning dehydration off don't belong in the ILC package. They only
make sense on a board that reads data in place from flash, and they need a guard that makes
writes to flash fault, so the board SDK sets them.

### Building it

The project is `src/coreclr/nativeaot/freertos/pkg/NativeAOT.ILCompiler.freertos.csproj`. It
builds ILC with the repo's own ILC project, into `artifacts/bin/coreclr/<host>.Release/ilc`,
and copies the JIT and the JIT interface from the SDK's ILC host package, which it downloads.
So far it has only been built and tested on win-x64. A package for another host has to be
built on that host.

```bash
# Lays the package out in pkg/obj/NativeAOT.ILCompiler.freertos/layout (or LayoutDir)
dotnet build src/coreclr/nativeaot/freertos/pkg/NativeAOT.ILCompiler.freertos.csproj
# Also writes artifacts/freertos-packages/NativeAOT.ILCompiler.freertos.<host RID>.0.1.0-dev.nupkg
dotnet pack src/coreclr/nativeaot/freertos/pkg/NativeAOT.ILCompiler.freertos.csproj
```

### How the Pico 2 sample uses it

The sample uses the ILC package the same way as the runtime package. By default its CMake
build lays one out in the build folder on every build, next to the runtime package, and the
two steps run in parallel. Together they take about 10 s when nothing changed. With
`NATIVEAOT_ILC_DIR` set to an unpacked `.nupkg`, the sample uses that folder instead. The
sample's `App.csproj` imports the props file by hand, and it picks the file name from the
host's RID.

The SDK's `IlcCompile` target doesn't count ILC as an input, so `App.csproj` deletes `App.o`
when the package's `ilc.dll` is newer than it, and ninja reruns the ILC step when `ilc.dll`
changes. ILC's other assemblies aren't built as reference assemblies in this repo, so
`ilc.dll` gets rebuilt whenever any of them changes. That makes ILC changes rebuild `App.o`
on their own; before the package, they needed `App.csproj` touched.

This step was checked on 2026-12-24. `App.o` built through the package is byte-identical to
the one the old in-repo ILC build produced from the same `App.dll`. A copy of the sample
outside the repo was configured with just the two unpacked `.nupkg`s and with
`NATIVEAOT_LIB_DIR` pointing at a folder that doesn't exist. It built with SDK 11.0.101,
since no `global.json` applies there, and that SDK picked the same 10.0.16 packs for
`net10.0`. Its image differs from the in-repo one in 17 bytes. 16 of them are App's module
ID: the SDK stamps the git commit into `App.dll`, and the copy isn't in a git repo. The 17th
is the Pico SDK's build date. That image passed every check on the board three times. A
scratch project with `PackageReference`s to both packages got `IlcToolsPath` and
`IlcSdkPath` pointing into them.

## The board SDK (separate repo)

The board SDK is `Pico2.Sdk`, an MSBuild project SDK in its own repo, which isn't published
yet. It wraps `Microsoft.NET.Sdk` the way `Microsoft.NET.Sdk.Web` does. A plain package
reference wouldn't work, because the SDK has to set `RuntimeIdentifier` and `PublishAot`
before restore, and NuGet only imports a package's props and targets after restore. An app's
project file shrinks to this:

```xml
<Project Sdk="Pico2.Sdk/0.1.0-dev">
  <PropertyGroup>
    <OutputType>Exe</OutputType>
    <TargetFramework>net10.0</TargetFramework>
  </PropertyGroup>
</Project>
```

The SDK references the runtime package and the ILC package for the host it runs on (from
`NETCoreSdkPortableRuntimeIdentifier`). It sets everything the sample's `App.csproj` sets by
hand: linux-arm, `PublishAot`, invariant globalization, dehydration off and the read-only
options, `DirectPInvoke`, hill climbing off, and CA2002 as an error. It also defaults the
configuration to Release, since ILC only optimizes in Release. ILC runs as part of
`dotnet build`, after the app compiles, through the same SDK targets the sample's `IlcObject`
target runs. Those targets expect what `dotnet publish` sets up for `PublishAot`, a
self-contained app without an app host, so the SDK sets `SelfContained` and the SDK's internal
`_RuntimeIdentifierUsesAppHost`, and it keeps the build from copying the linux-arm runtime
pack into `bin`. Then it configures the board's CMake project in the app's `obj` folder and
builds it. MSBuild writes the app's name, the ILC object, the runtime package's folder and the
app's C files into an `app.cmake` that the CMake project includes, so CMake reconfigures by
itself when one of them changes. The `.uf2` and `.elf` go next to the app's assembly in `bin`,
and `RunCommand` is `picotool load -x -f`, so `dotnet run` flashes the board and starts the
app.

The board's half of the C host ships as source in the SDK package and builds once per app,
like the generic half in the runtime package. The Pico SDK is a source library configured per
project (board, stdio, clocks), and the FreeRTOS kernel, the glue and the host compile against
the app's `FreeRTOSConfig.h`. The SDK carries its own copy of the kernel: the sources, headers,
heaps and `RP2350_ARM_NTZ` port from Raspberry Pi's FreeRTOS-Kernel fork at commit `4f7299d`,
the commit the runtime package was built against, which the kernel's MIT license allows. It
doesn't read `FREERTOS_KERNEL_PATH`, since a kernel set up for another project could be a
different version. The rest of the tools come from where Raspberry Pi's Pico extension for VS
Code installs them, under `~/.pico-sdk`, unless the Pico SDK's own environment variables
(`PICO_SDK_PATH`, `PICO_TOOLCHAIN_PATH`) or properties in the project say otherwise. The Pico
SDK and the toolchain are pinned, to Pico SDK 2.3.0 and GCC 13.3 (`13_3_Rel1`), the versions
the board has been checked with. The extension pairs Pico SDK 2.3.0 with GCC 15.2 instead,
which doesn't link the image yet (see below), and installs GCC 13.3 for Pico SDK 2.1.0. CMake,
Ninja and picotool can be any version, and the SDK takes the newest
one in `~/.pico-sdk` or falls back to `PATH`. The picotool it finds also goes to the Pico SDK's
CMake, so the Pico SDK doesn't fetch and build picotool from source. The repo's template
package, `Pico2.Templates`, has the `pico2` template for `dotnet new`: a project file, a
`Program.cs` that says hello and blinks the LED with the hardware library's `GpioPin`, and,
with `--feed`, a `NuGet.config` that lists the folder with the packages, since none of them
is published.

The image's settings are MSBuild properties an app sets in its project file.
`PicoGCHeapSize`, `PicoFrozenHeapSize`, `PicoMainStackSize` and `PicoThreadStackSize` become
the runtime package's `NATIVEAOT_GC_HEAP_SIZE`, `NATIVEAOT_FROZEN_HEAP_SIZE`,
`NATIVEAOT_MAIN_TASK_STACK_SIZE` and `NATIVEAOT_TASK_STACK_SIZE` defines for the glue and the C
host, with the sample's values as defaults (224 KB, 2 KB, 16 KB and 8 KB).
`PicoDoubleImplementation` picks the Pico SDK's double routines for the image with
`pico_set_double_implementation`, so `compiler` gives an app IEEE 754 subnormals the way
`-DPICO_DEFAULT_DOUBLE_IMPL=compiler` does for the sample. The SDK checks the values before
CMake runs, and leaves out the Pico SDK's `none`, which would take away the routines the
runtime emulates double precision instructions with. A change rebuilds the C side of the
image without running ILC again.

GCC 15.2 doesn't link the image yet, though. ILC's ARM32 ELF writer
(`ElfObjectWriter.EmitSymbolTable`) makes a Thumb `b.w` thunk for every undefined symbol and
points every relocation against the symbol at its thunk. That's what the thunks are for with
functions, but the runtime's data symbols get them too, `RhpTrapThreads` and
`__security_cookie` among them (both `ExternDataSymbolNode`s). GCC 13.3's linker accepted a
Thumb branch to a data symbol, while GCC 15.2's rejects it ("Unknown destination type
(ARM/Thumb)"). The redirect also means managed code reads the thunk's code where it means to
read those two variables: the 109 places in `Pico2.Checks` that check `RhpTrapThreads` always
see it set and take the slow path, and the 171 places that check the stack cookie compare
against a constant instead of the runtime's random value. Upstream main has the same code.
Until ILC skips thunks for data symbols, Pico2.Sdk stays on GCC 13.3.

The NativeAOT targets also look for a Linux linker (`clang` or `gcc`) on `PATH` before ILC runs,
in `SetupOSSpecificProps`, and for objcopy when they strip symbols. Neither runs here, but the
same target adds the `DirectPInvoke` entries for `System.Native` and the other framework
libraries, so it has to run. The SDK points the linker check at `dotnet` and turns symbol
stripping off. The sample didn't run into this, because a MinGW gcc happens to be on `PATH`.

`pico2-hello` splits three ways. The first part is the generic C host, in this repo (see
[The C host](#the-c-host)). The second part is the RP2350 board layer: `main.c`,
`fault_handler.c`, the crash log, the ROM and flash guards, stdio input, `FreeRTOSConfig.h`, and
the Pico SDK CMake. The third part is app code: `app_gpio.c`, `app_callback.c` and the checks
in `Program.cs`. Pico2.Sdk has copies of the board layer and of the app code, which became its
test app, `Pico2.Checks`, the start of the Phase 8 test app. `pico2-hello` keeps its own copies
for now, because it builds against the runtime in this repo's build folder instead of against
packages, which makes it the quicker way to try a runtime change on the board. The hardware
library has its own GPIO wrappers now. `Pico2.Checks` keeps `app_gpio.c` for its GPIO check,
which checks P/Invoke into C rather than the library.

The SDK was checked on 2026-12-24. `Pico2.Checks`, built with `dotnet build` from the packed
SDK and the two runtime packages, passed every check on the board three times. Its log matched
the sample's except for the boot line, which now prints the app's name, and its code is 40
bytes bigger, from the longer name. Running ILC again after the change that skips the runtime
pack copy gave a byte-identical image. `dotnet run` flashed the board and started the app, a
lock on a string literal failed the build with CA2002, and a hello-world app outside the repo,
with just the project file above and a `NuGet.config`, built, flashed and ran.

The `~/.pico-sdk` search and the kernel copy were checked on 2026-12-26. With the copy of the
kernel, `Pico2.Checks` builds the same code as with the external kernel at the same commit;
only the build date and the assembly's MVID differ. A build with every Pico environment
variable unset and a `PATH` of just dotnet and Windows found everything in a stand-in
`~/.pico-sdk` laid out the way the extension lays it out: Pico SDK 2.3.0, CMake 4.3.4, Ninja
1.13.2, picotool 2.3.1 and GCC 13.3. It built the same code again. The same build with GCC 15.2 compiled everything and failed to link, as described
above. Later that day, that image passed every check on the board three times, with the same
log as the sample apart from the boot line.

The template was checked the same day. Installed from its package into a separate template
store (`--debug:custom-hive`), `dotnet new pico2 -n Blink --feed <folder>` wrote `Blink.csproj`,
`Program.cs`, `led.c` and a `NuGet.config` listing the folder, and leaving out `--feed` left
out the `NuGet.config`. `dotnet build` built the app into an image that takes about 936 KB of flash. `dotnet run`
flashed it, and its USB serial port printed `Hello from Blink!`.

The image settings were checked on 2026-12-26 too. With the defaults, `Pico2.Checks` built the
same code as before. Other sizes reached the image: `s_gcHeap` and `s_frozenHeap` took the new
sizes, and the stack sizes reached the compile flags. With `PicoDoubleImplementation` set to
`compiler`, the image linked libgcc's double routines, which the Pico SDK's linker script runs
from RAM, for 12 KB more static RAM. `Pico2.Checks.csproj` defines `SUBNORMAL_DOUBLES` for that
setting, so its doubles check expects `double.Epsilon * 4` to stay a subnormal, and the image
passed every check on the board three times.

The template moved to the hardware library on 2026-12-27. Its project file references
`Pico2.Hardware`, its `Program.cs` blinks the LED with `GpioPin.OpenOutput(GpioPin.LedNumber)`
and `Toggle`, and `led.c` is gone. Created the same way, `Blink` built into an image that takes
about 937 KB of flash, 728 bytes more than with `led.c`. `dotnet run` flashed it, and its USB
serial port printed `Hello from Blink!`.

## The hardware library (separate repo)

Managed wrappers for the Pico SDK belong with the board SDK, not in this repo and not in a
fork of dotnet/iot. This repo doesn't ship any hardware APIs, which is why dotnet/iot exists,
and the wrappers depend on the Pico SDK and change at the board's pace. A fork of dotnet/iot
isn't needed either. `System.Device.Gpio`'s `GpioDriver`, `I2cDevice`, `SpiDevice` and
`PwmChannel` are abstract classes built for outside implementations, so a Pico package can
reference `System.Device.Gpio` from NuGet and subclass them.

The library has two layers. The lower layer mirrors the Pico SDK: GPIO, interrupts,
timers and alarms, PIO, DMA, UART, I2C, SPI, PWM, ADC and the watchdog. The upper layer
implements dotnet/iot's abstractions on top of it, so the device bindings in
`Iot.Device.Bindings` run unchanged.

`Pico2.Hardware`, in the board SDK's repo, started on 2026-12-27 with GPIO. Its lower layer is
`GpioPin`, a struct that opens a pin as an output or as an input with a pull resistor and
writes, reads and toggles it through the Pico SDK with `SuppressGCTransition`. A write takes
0.4 us on the Pico 2, against 3.0 us for a plain P/Invoke of the same C function, and doesn't
allocate. `GpioPin.EnableEvents` calls a handler for a pin's edges through the interrupt
hand-off described below: a C interrupt handler on core 0 queues each edge with its time in a
32-entry FreeRTOS queue, and a managed thread named `gpio events` calls the handlers. Edges
closer together than the interrupt handler can take them merge into one event, and edges that
find the queue full get counted and dropped. 2,000 back-to-back toggles delivered 32 events
and dropped 62, and the app kept running. The upper layer is `PicoGpioDriver`, a `GpioDriver`
with callbacks and `WaitForEvent`, and `PicoGpioController` (see below). The library's checks
app drives an unconnected GP15 and reads it back through the pin's own input, and it passed
every check on the board three times. The checks also ran into the RP2350's erratum E9: with
only the pull-down on, a pin that a pull-up had lifted stayed high for at least 100 ms, so the
pull-down has to go on while the pin still drives low.

A check on 2026-12-24 showed that `System.Device.Gpio` 4.3.0 from NuGet works under NativeAOT
on FreeRTOS. The check used a copy of the Pico 2 sample outside this repo, with a package
reference to `System.Device.Gpio`. Its GPIO check blinked the LED through `GpioController`,
using a small `GpioDriver` subclass that calls `gpio_init`, `gpio_set_pulls` and the sample's
`app_gpio.c` shims. ILC didn't report any trim warnings, and the image passed every check on
the board three times with the same log as the sample. Flash grew by 29.5 KB and static RAM by
160 bytes. About 8.6 KB of that flash is `ConcurrentDictionary` code, which `GpioController`
uses to track open pins, 3.5 KB is `System.Device.Gpio`'s own code, and 3.2 KB is more of
CoreLib, partly for formatting `PinMode` in exception messages. The rest is the type data,
metadata, unwind and GC info that goes with that code. Only `GpioController`, `GpioDriver`,
`GpioPin`, `PinValue` and `PinMode` stay in the image, because the `GpioController(GpioDriver)`
constructor doesn't reach `GetBestDriverForBoard`. So the Linux and Windows drivers and the
libgpiod interop don't compile in, and the app doesn't touch the file system. Opening a pin
takes 784 bytes of GC heap.

`GpioController.Write` allocates, though. It stores each value in a
`ConcurrentDictionary<int, PinValue?>`, and because `ConcurrentDictionary` can't overwrite a
struct value atomically, every write allocates a new 24-byte node. On the Pico 2, 10,000
writes took 368 ms, including the GCs they caused, while 10,000 reads took 40 ms without
allocating anything, and 10,000 direct P/Invoke calls to the `gpio_put` shim took 30 ms.
`System.Device.Gpio`'s own `GpioPin.Write` goes through the same path. So a binding that
bit-bangs a protocol through `GpioController` makes garbage on every edge, which is why the
hardware library's lower layer has pin access that doesn't go through `GpioController`. A
driver can't avoid the allocation, since it happens in `GpioController` before the driver gets
called, but a subclass of `GpioController` can, because `Write` and `SetPinMode` are virtual
and only `SetPinMode` reads the dictionary back. `PicoGpioController` overrides both and writes
the RP2350's output latch, which keeps its level while a pin is an input. In the library's
checks, its `Write` took 1.5 us and didn't allocate, against 19.9 us and 24 bytes for
`GpioController.Write`. A change in dotnet/iot that stores the value in a type
`ConcurrentDictionary` can write atomically would still fix it for everyone.

Many bindings also fall back to `new GpioController()` when the caller doesn't pass one, which
keeps `GetBestDriverForBoard` and the Linux and Windows drivers reachable. That doesn't link at
all. The board detection and the drivers need 25 `SystemNative_*` functions, for files,
processes and native library loading, that the FreeRTOS runtime doesn't have. ILC compiles the
fallback whether or not the app passes a controller in, so a binding with that fallback doesn't
link either way.

Pin events need the interrupt hand-off described next.

Managed code can't run in an interrupt handler. A handler runs outside any task and can't
block, while managed code might have to wait for a GC or allocate. So a C handler posts the
event to a FreeRTOS queue or task notification, and a managed thread raises the .NET event.
The Pico SDK runs GPIO edge, alarm and repeating timer callbacks in interrupt context, so all
of them follow that pattern. Anything with tight timing belongs in PIO or DMA anyway.

Some of the library is C that has to compile with the app's host build. That includes the PIO
programs (pico-examples has `ws2812.pio`, `uart_tx.pio`, `uart_rx.pio` and `i2c.pio`, which
pioasm turns into headers at build time), and shims for the Pico SDK's `static inline`
functions, such as `gpio_put` and most of the `pio_sm_*` calls. So `Pico2.Hardware`'s package
carries its C sources in `native/`, and its `build/Pico2.Hardware.targets`, which NuGet imports
into the app, adds them to `PicoNativeSource`, the item Pico2.Sdk compiles an app's own C files
from. They build into the image with the app's, and `DirectPInvoke` binds the calls. The
managed half is an ordinary class library that builds with the stock SDK.

USB device support is the hardest part, because TinyUSB is configured at compile time and the
sample's USB serial stdio already owns it. Exposing CDC serial as a `Stream` is the place to
start. The inter-core FIFO is free once the system is running, since FreeRTOS's RP2350 port
signals the other core with a doorbell. A managed thread can run on either core under the SMP
scheduler, though, so `Channel<T>` or a lock already covers messages between threads.

## Steps

1. The runtime package. Done: `src/coreclr/nativeaot/freertos/pkg`, and the Pico 2 sample
   builds against it.
2. The ILC package. Done: `src/coreclr/nativeaot/freertos/pkg`, and a copy of the sample
   outside the repo builds from the two packages.
3. The board SDK's repo, `Pico2.Sdk`. Done: its MSBuild SDK builds an app from the two
   packages with `dotnet build` and flashes it with `dotnet run`, finds its tools under
   `~/.pico-sdk`, and carries the FreeRTOS kernel, the board's half of the C host and the
   sample's checks, and its template package creates an app with `dotnet new pico2`. The
   generic half of the C host is in `src/coreclr/nativeaot/freertos/host`, in the runtime
   package.
4. The hardware library, `Pico2.Hardware`, in the board SDK's repo. Started: GPIO pins, pin
   events and a `System.Device.Gpio` driver, and the template blinks the LED with it. Next
   come the hardware UART, I2C and SPI, then PWM, the ADC, the watchdog and alarms, then PIO
   and DMA with the PIO drivers (WS2812, PIO UART, PIO I2C), then USB CDC.

## Open questions

The package IDs `NativeAOT.Runtime.freertos-arm` and `NativeAOT.ILCompiler.freertos.<host RID>`
are placeholders, and Pico2.Sdk's repo isn't published, until there's somewhere to publish
them. The version, `0.1.0-dev`, should eventually say which .NET version the packages
match, because the runtime package's CoreLib has to match the framework libraries in the
SDK's linux-arm runtime pack, and ILC has to agree with the SDK's JIT on the JIT interface.
This repo is on 10.0 servicing, and the sample targets `net10.0`. Nobody has built the ILC
package for a host other than win-x64 yet. Since that ILC is framework-dependent, a machine
with only a newer SDK and without the .NET 10 runtime couldn't run it, unless the package
lets ILC roll forward to a newer runtime, which nobody has tried.
