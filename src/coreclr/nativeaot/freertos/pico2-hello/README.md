# Pico 2 sample: NativeAOT on FreeRTOS

A Raspberry Pi Pico 2 (RP2350, Cortex-M33) app that runs an ILC-compiled C# program under
FreeRTOS with the NativeAOT runtime. It's also the end-to-end test for the FreeRTOS port:
the C# app checks the GC, exceptions, null references, double math and unaligned data, blinks the LED through
P/Invoke, starts and joins threads, runs a GC while another thread is busy in managed code,
uses the thread pool, timers and `async`/`await`, checks `RuntimeHelpers.TryEnsureSufficientExecutionStack`, prints a line per check with `Console.WriteLine`, echoes a line read with `Console.ReadLine`,
and `Main` returns 42 when the checks all pass.

The background, the problems found on the way and the reasoning behind each fix are in the
[Phase 5 plan](../../../../../docs/design/coreclr/freertos/freertos-phase5-plan.md).

## Prerequisites

- **Pico SDK** 2.x, with `PICO_SDK_PATH` pointing at it (tested with 2.3.0).
- **Raspberry Pi's FreeRTOS kernel fork** (`https://github.com/raspberrypi/FreeRTOS-Kernel`),
  with `FREERTOS_KERNEL_PATH` pointing at it. Upstream FreeRTOS has no RP2350 port.
- **ARM GNU toolchain** (`arm-none-eabi-gcc`, tested with 13.3) and Ninja.
- **.NET SDK** matching the repo's `global.json` (10.0.115), with `dotnet` on `PATH`. ILC
  comes from the FreeRTOS ILC package (`../pkg`), which the build lays out by compiling ILC
  from this repo; that takes a few minutes the first time. Only this repo's ILC can keep
  method tables and string literals in flash (see RAM below). The JIT it uses still comes
  from the SDK's ILC package, so building ILC doesn't need a native toolchain. CoreLib and
  the runtime libraries come from the FreeRTOS runtime package (`../pkg`), which the build
  lays out from the runtime build. That step compiles NativeAOT's CoreLib (with TypeLoader,
  Reflection.Execution and StackTraceMetadata) from this repo for linux-arm, in
  `artifacts/freertos-corelib`, against the offsets in the runtime build's `AsmOffsets.cs`,
  so the runtime libraries have to be built first. The other framework libraries still come
  from the SDK's runtime package. See
  [the packaging design](../../../../../docs/design/coreclr/freertos/freertos-packaging.md)
  for what's in the packages and where they're headed.
- **The FreeRTOS runtime libraries**, built with the repo build for `-os freertos -arch arm`
  (see `eng/build.ps1`). Once that build folder is configured, `ninja nativeaot/all` in
  `artifacts/obj/coreclr/freertos.arm.Debug` rebuilds them. Changes to
  `eng/common/cross/toolchain.freertos-windows.cmake` only apply to a freshly configured
  build folder.
- **picotool** to flash and to read the crash log.

## Build

Configure a build folder once, from the repo root. `artifacts/` is git-ignored, so
`artifacts/obj/pico2-hello` works well as `<build dir>`:

```bash
export PICO_SDK_PATH=<path to pico-sdk>
export FREERTOS_KERNEL_PATH=<path to FreeRTOS-Kernel>
cmake -G Ninja -S src/coreclr/nativeaot/freertos/pico2-hello -B <build dir>
```

In PowerShell, set the variables with `$env:PICO_SDK_PATH = "<path to pico-sdk>"` and so on.
Keep them set in any shell you build from, since ninja reruns CMake when `CMakeLists.txt`
changes. Then build:

```bash
ninja -C <build dir>
```

Every build first lays out both packages, side by side. It lays out the ILC package in
`<build dir>/nativeaot-ilc`, rebuilding ILC if its source changed. It lays out the runtime
package in `<build dir>/nativeaot-runtime`, copying the runtime libraries from
`NATIVEAOT_LIB_DIR` and rebuilding CoreLib if its source or the runtime's `AsmOffsets.cs`
changed. Together that takes about 10 s when nothing changed, and it only touches files that
changed, so the later steps only rerun when something did. So `ninja` is the only step after
changing the C# app, ILC (`src/coreclr/tools/aot`) or CoreLib
(`src/coreclr/nativeaot/System.Private.*` or `src/libraries/System.Private.CoreLib`): it
reruns ILC when anything in `App/`, ILC or CoreLib changes (about a minute) and relinks when
the runtime libraries change. After changing the runtime itself
(`src/coreclr/nativeaot/Runtime` or `src/coreclr/gc`), rebuild the libraries first with
`ninja nativeaot/all` (see Prerequisites).

To build against packed packages instead, set `NATIVEAOT_ILC_DIR` and `NATIVEAOT_RUNTIME_DIR`
to the folders of unpacked `.nupkg`s (see `../pkg`). The build then doesn't use anything else
from this repo, so a copy of this folder outside the repo builds too. The image comes out the
same, apart from the build date the Pico SDK stamps into it and, for a copy outside the repo,
App's module ID, because the SDK stamps the git commit into `App.dll`.

The output is `<build dir>/pico2_hello.uf2` (and `.elf`). CMake options:

| Option | Default | What it does |
|--------|---------|--------------|
| `NATIVEAOT_LIB_DIR` | `artifacts/obj/coreclr/freertos.arm.Debug` | The runtime build the package gets laid out from: its libraries, and the `AsmOffsets.cs` CoreLib gets built with |
| `NATIVEAOT_RUNTIME_DIR` | empty | An unpacked runtime package to use instead of laying one out from `NATIVEAOT_LIB_DIR` |
| `NATIVEAOT_ILC_DIR` | empty | An unpacked ILC package for this host to use instead of laying one out from this repo's ILC |
| `MANAGED_OBJECT` | empty | Link this ILC object instead of building `App/` |
| `NATIVEAOT_GC_HEAP_SIZE` | 229376 | GC heap in bytes. 224 KB is what a 128 KB small object segment needs; anything more, up to 416 KB, goes unused (see the PAL README) |
| `PICO_DEFAULT_DOUBLE_IMPL` | `pico` | The SDK's own option for which double routines to link. `pico` uses the RP2350's double coprocessor, which flushes subnormals to zero. `compiler` uses libgcc's IEEE 754 routines, which keep them but cost about 9 KB more RAM (see Doubles below) |

The glue's other options (`NATIVEAOT_GC_HEAP_SECTION` to put the GC heap in PSRAM,
`NATIVEAOT_FROZEN_HEAP_SIZE`, `NATIVEAOT_TASK_STACK_SIZE`, `NATIVEAOT_TLS_INDEX`) are described
at the top of `src/coreclr/nativeaot/Runtime/freertos/PalFreeRTOSGlue.c`.

## Run

Hold BOOTSEL while plugging the board in, then:

```bash
picotool load -x <build dir>/pico2_hello.uf2
```

You only need BOOTSEL by hand the first time. When the app ends (`Main` returns or it
crashes) it reboots into BOOTSEL itself, so the next `picotool load -x` just works. If the app
is still running, for example waiting for input, `picotool load -x -f` reboots it into BOOTSEL
first.

If picotool fails partway through a load (it can, for example with
`picoboot::connection_error`), flash can be left with a half-written image, and the next boot
crashes at startup in confusing ways. Load it again; `picotool load -v` also checks what was
written.

Output goes to USB serial and UART0 (GP0/GP1). Open the USB serial port in any serial
terminal; the baud rate doesn't matter. At boot the app waits up to 15 s for a host to
open the USB serial port, because USB serial drops anything printed before that. A passing run
prints:

```
pico2_hello booted, usb connected: 1
starting managed Main
Hello from C# on the Pico 2
GC: pass
exceptions: pass
null references: pass
doubles: pass
GPIO: pass
threads: pass
thread cleanup: pass
GC with a busy thread: pass
GC with a thread making calls: pass
GC from a higher priority thread: pass
interface calls while switching threads: pass
delegate callbacks from C: pass
thread pool: pass
timers: pass
async: pass
execution stack: pass
thread priority: pass
locks on both cores: pass
interlocked on both cores: pass
GC with both cores allocating: pass
unaligned access: pass
Type a line:
You typed: hello from the PC
managed Main returned 42
exit(42)
```

The middle lines come from `Console.WriteLine` in the C# app. The GPIO check blinks the
board's LED three times. The threads check has two threads take turns on a lock, and the
thread cleanup check starts and joins 20 threads one after another, more than fit in RAM at
once. The next three run a GC while another thread is busy in managed code, in a loop with no
calls or in a method with no GC safe points, so the GC has to hijack it; the spinning thread
then checks its registers came back intact. In the third, `Main` first raises itself to
`ThreadPriority.AboveNormal`, one FreeRTOS priority above the spinner, so `Thread.Start` and
the GC have to let a lower priority task run.
Next, `Main` and another thread make a million interface calls between them, with the
scheduler switching between the two every tick, and check every result: the runtime's
dispatch stubs must not lose an argument when an interrupt lands in them. The delegate
callbacks check does the same for C calling back into C#: `app_callback.c` calls a delegate
100,000 times through the function pointer `Marshal.GetFunctionPointerForDelegate` returns,
with a timer interrupting every 10 us. If the runtime's thunk loses its data, the run ends in
a HardFault in `RhCommonStub`. Then it queues work to the thread pool, waits on a `Timer` and
`Task.Delay`, and runs an `async` method that awaits both `Task.Delay` and `Task.Run`. The
execution stack check recurses on the managed task and on an 8 KB thread until
`TryEnsureSufficientExecutionStack` says to stop, the way Regex and System.Text.Json do, then
throws, catches and runs a GC there; if CoreLib didn't keep enough stack in reserve for that,
the run ends in a stack overflow. The thread priority check sets `Thread.Priority` before
`Start`, on a running thread from another one, and on `Main` itself, and reads each task's
FreeRTOS priority back with `uxTaskPriorityGet`. The last three run two threads at once on
different cores, which each check confirms by reading SIO's CPUID register as it goes. The
threads take the same lock 20,000 times each, sometimes holding it for a tick so the other one
has to wait and be woken from the other core; count with 32-bit and 64-bit `Interlocked` calls,
where the 64-bit counters start just under 2^32 so they carry partway through; and allocate
about 2 MB each while checking the newest objects they keep, so the GC runs dozens of times,
started from either core, and usually has to stop a thread running on the other one. Every
count has to come out exact, and every kept object intact. The unaligned access check stores
and loads an `int`, a `long`, a `float` and a `double` at odd addresses, the way code that
reads packed data does. After the checks it asks for a line with `Console.ReadLine` and prints it back. Type it in the
serial terminal and press Enter; nothing echoes while typing, since the port isn't treated as a terminal. If no host has
the USB serial port open, stdin reports end of file instead (`stdio_input.c`), the app prints
`No input`, and the run finishes on its own. That also means UART input is only read while a
host has the USB serial port open.

Typing `overflow` tests a stack overflow instead: the app recurses until the managed task's
16 KB stack runs out. A stack overflow ends a .NET process, so the run stops there and the
crash log ends with `HardFault: stack overflow in task 'managed'`.

Typing `throw` tests an unhandled exception, which also ends the run:

```
Unhandled exception. System.InvalidOperationException: You typed throw
   at Program.EchoLine() + 0xeb
   at Program.Main() + 0x61b
exit(1)
```

The method names come from the stack trace metadata ILC puts in the image, about 140 KB of
flash for this app. Looking a frame up takes about 10 ms, because the lookup scans ILC's
table instead of copying it into a sorted array, which would take more of the GC heap than it
has to spare (`IsCopyWorthItsMemory` in
`src/coreclr/nativeaot/System.Private.StackTraceMetadata`). The offset after each name is from
the start of the method. For a source line, add it to the method's address from `nm` and give
`addr2line` the sum:

```bash
arm-none-eabi-nm <build dir>/pico2_hello.elf | grep ' App_Program__EchoLine$'
# 10048290 T App_Program__EchoLine, so the frame is at 0x10048290 + 0xeb = 0x1004837b
arm-none-eabi-addr2line -f -p -s -e <build dir>/pico2_hello.elf 0x1004837b
```

```
App_Program__EchoLine at Program.cs:84
```

Use the ELF from the same build as the board's image; addresses change with every build.

When `Main` returns, the app also saves its output to flash (see Crash log below).
A failing check prints `fail` with a code, and `Main` returns that code instead of 42 (see
`App/Program.cs`): 1-3 GC, 10-17 exceptions, 20-23 null references, 30-38 doubles, 40-41
GPIO, 50-52 threads, 53-54 thread cleanup, 55-57 the three GC checks with a busy thread,
60-63 thread pool, 64-66 timers, 67-68 async, 70-71 interface calls, 72 delegate callbacks,
80-83 execution stack, 90-94 thread priority, 100-101 locks on both cores, 110-113
interlocked on both cores, 120-122 GC with both cores allocating, 130-133 unaligned access.

## Calling C from C#

The GPIO check calls C through P/Invoke. Two things make that work on a statically linked
image:

- **`DirectPInvoke`.** `App.csproj` lists the `pico` library name under `DirectPInvoke`, so
  ILC turns `[DllImport("pico")]` methods into plain calls the linker resolves. Without it,
  ILC binds them at run time through `NativeLibrary`, and the link fails on
  `SystemNative_LoadLibrary` and friends, since there's no `dlopen`.
- **Real functions to call.** `gpio_init` is an ordinary SDK function, so C# calls it
  directly. `gpio_set_dir`, `gpio_put` and `gpio_get` are `static inline` in the SDK's
  headers, so there's no symbol to bind to; `app_gpio.c` wraps them. FreeRTOS's
  `uxTaskPriorityGet`, which the thread priority check calls, is an ordinary function too.

Native code called this way runs in the calling thread's task with the bootrom locked (see
`rom_guard.h`); anything that calls into the bootrom has to open it first.

C can call back into C# too. `Marshal.GetFunctionPointerForDelegate` hands out a function
pointer for a delegate, which is a small thunk the runtime writes into RAM. The first one
takes a block of 204 thunks, 8 KB of `malloc` heap that stays allocated. A static method
marked `[UnmanagedCallersOnly]` doesn't need a thunk; its address (`&Method`) works as a
function pointer on its own.

## Files

The C code around the app comes in three parts. The generic host is the code any FreeRTOS
Cortex-M33 board needs: the task that runs managed `Main`, `malloc`'s lock (see below) and the
HardFault handler that hands faults in managed code to the runtime. It comes from the runtime
package's `host/` folder (source in `../host`), and the build compiles it against this app's
`FreeRTOSConfig.h`, like the glue. The board layer is everything specific to the RP2350 and the
Pico SDK: `main.c`, `fault_handler.c`, `crash_log.c`, the ROM and flash guards, `stdio_input.c`,
`FreeRTOSConfig.h` and `CMakeLists.txt`. The host calls the board through the
`nativeaot_board_` hooks in `nativeaot_host.h`. The rest is the app: `App/`, `app_callback.c`
and `app_gpio.c`.

| File | What it does |
|------|--------------|
| `App/` | The C# app. `IlcObject` (in `App.csproj`) runs publish only as far as ILC, so it writes `App.o` without trying to link a Linux executable. The ILC package's props file (from `FreeRTOSIlcDir`) has the SDK run the package's ILC in place of the one in the SDK's ILC package, and the runtime package's props file (from `FreeRTOSRuntimeDir`) points ILC at the package's CoreLib. `.globalconfig` makes a `lock` on a string a build error (CA2002), since string literals are in flash. Empty `Directory.Build.props`/`.targets` keep the repo's build settings out |
| `CMakeLists.txt` | Standalone Pico SDK project: lays out the ILC and runtime packages, runs ILC on `App/`, and links the result with the package's runtime libraries and bootstrapper, FreeRTOS and the SDK |
| `main.c` | Starts stdio (with the UART RX pin pulled up, so an unwired RX doesn't read as a break and put a 0x00 into stdin) and hands over to the host, which runs the bootstrapper's `main` (renamed `nativeaot_main`) in a FreeRTOS task and calls `exit` with its result. The host runs that task on core 0 until the board's `nativeaot_board_before_main` has locked core 0 out of the bootrom and flash, and then lets it and the runtime's tasks run on either core. Also locks core 1 out of the bootrom and flash when it starts |
| `app_callback.c` | Calls a C# delegate through its function pointer, for the delegate callbacks check |
| `app_gpio.c` | C wrappers for the SDK's inline GPIO functions, for the C# app's P/Invokes |
| `FreeRTOSConfig.h` | The SMP kernel on both cores, with the app's tasks free to run on either one, heap_3, static allocation on, and what `PalFreeRTOSGlue.c` and the RP2350 port require |
| `crash_log.c` | Keeps a copy of everything printed and saves it to flash on exit or an unrecoverable fault, on either core |
| `fault_handler.c` | The board's side of the host's HardFault handler, which sends managed faults to the runtime as `NullReferenceException` and double precision VFP instructions to the runtime's emulation. This file gets the rest: it reopens the bootrom for interrupt handlers that touch it, explains the faults the ROM and flash guards cause, and sends everything else, stack overflows (a task hitting its PSPLIM stack limit) included, to the crash log. Also points the SDK's HardFault vector at the host's handler |
| `flash_guard.h`, `flash_guard.c` | Makes flash read-only for the calling core (MPU region 0; each core has its own MPU), so a write to the method tables or string literals ILC keeps there (such as a `lock` on a literal) faults instead of being silently dropped |
| `rom_guard.h`, `rom_guard.c` | Locks each core out of the bootrom so null dereferences fault. The cores share the register, so each one only changes its own bit |
| `stdio_input.c` | newlib's `_read` for stdin (so `Console.ReadLine`): sleeps a tick between polls instead of the SDK's busy-wait, and reports end of file when no host has the USB serial port open |
| `cpu_attributes.c` | Empty; its ARM attributes get copied onto the ILC object |

## Crash log

Everything printed also goes into a 4 KB RAM ring. On `exit`, `abort` (the runtime's
`RhFailFast`), an SDK `panic` or an unrecoverable HardFault, it's written to the last flash
sector and the board reboots into BOOTSEL. The bootrom clears RAM on the way into BOOTSEL,
which is why it goes to flash. Core 0 does the saving: it resets core 1 first, since
FreeRTOS runs code from flash on it too, and erasing flash would pull that code out from
under it. A crash on core 1 hands off to core 0 with an NMI, which core 0 takes even with
interrupts off (`crash_log.c` routes TIMER1's last alarm interrupt to it). Read the log from
BOOTSEL with:

```bash
picotool save -r 0x103ff000 0x10400000 crash_log.bin
```

HardFault entries include the stacked `pc` and `lr` and the fault status registers, and say
what went wrong when the handler knows. A stack overflow only gets the task's name: the core
had no room to stack `pc` and `lr`.

## The bootrom and null references

NativeAOT doesn't emit null checks for small field offsets; it counts on reads near address 0
faulting. On the RP2350, address 0 is the bootrom, which is readable, so `rom_guard.c` locks
the cores out of it (through `ACCESSCTRL`): core 0 right before managed `Main` starts, and
core 1 when it starts, before FreeRTOS runs anything there. A null field read
or write is then a precise bus fault, and the host's HardFault handler hands it to the runtime
(`PalFreeRTOS_HandleFault`), which raises `NullReferenceException`.

The bootrom is also a library the SDK calls, and some native code reads address 0 by accident.
The rules for native code:

- **In a task**, open the bootrom around anything that uses it:

  ```c
  rom_guard_state_t state = rom_guard_begin();
  // ... call into the bootrom ...
  rom_guard_end(state);
  ```

  That only opens it to the calling core, and interrupts stay off there in between, so no
  managed code on either core can run while it's open. These are
  already wrapped with the linker's `--wrap` (see `CMakeLists.txt`): `flash_range_erase`,
  `flash_range_program`, `flash_flush_cache`, `flash_do_cmd_cs`, `flash_get_unique_id`,
  `rom_reset_usb_boot` and `rom_reset_usb_boot_extra` (BOOTSEL reboots, including
  picotool's reset request and the 1200 baud reset), and TinyUSB's `tud_task_ext`. A managed
  API that writes flash would P/Invoke native code that calls these. Other bootrom calls
  (OTP, partition tables, `rom_get_sys_info`, ...) need their own `rom_guard_begin`/`end`;
  forgetting one is a HardFault, and the crash log says so.
- **In an interrupt handler**, nothing to do. The fault handler opens the bootrom when a
  handler touches it and pends PendSV; a wrapper around FreeRTOS's `PendSV_Handler` locks it
  again before the core returns to a task. Managed code only runs in tasks, so it never runs
  with the bootrom open. This covers TinyUSB, which reads address 0 on every control
  transfer.

## Other things the build takes care of

- **ILC object attributes**: ILC tags its object `arm7tdmi`, and ld won't mix that with
  ARMv8-M, so the attributes of an M33 object (`cpu_attributes.c`) are copied onto it.
- **`main`**: the runtime build renames the bootstrapper's `main` to `nativeaot_main` on
  FreeRTOS, so the SDK's startup code can call the app's own `main`.
- **Enum sizes**: the runtime and the ILC object use 4-byte enums, the SDK and this app's C
  code variable-size ones. Nothing crosses that boundary with an enum, so ld's warning is off
  (`--no-enum-size-warning`).
- **new/delete**: the runtime's `libstdc++compat` provides them (and the SDK's are turned off),
  so libstdc++'s exception support and libgcc's unwinder stay out of the link.
- **Thread-local storage**: `pico_set_thread_local_implementation(... global)`, so the glue's
  per-task `__emutls_get_address` is the one that links.
- **malloc**: FreeRTOS (heap_3) and the runtime share newlib's heap, so they need one lock.
  heap_3 suspends the scheduler around its calls, and with the SDK's malloc mutex guarding the
  rest, heap_3 could end up waiting on that mutex with the scheduler suspended, which FreeRTOS
  asserts on. So the mutex is off (`PICO_USE_MALLOC_MUTEX=0`), and the host's
  `__malloc_lock` suspends the scheduler for every `malloc`. That covers both cores, because
  the SMP kernel holds a spinlock while the scheduler is suspended, so a `malloc` on the other
  core waits for it. `PICO_MALLOC_PANIC=0` makes running out return null instead of panicking, so
  the runtime throws
  `OutOfMemoryException` (from `Thread.Start`, say).
- **RAM**: of the RP2350's 512 KB of main SRAM, the GC heap takes 224 KB, ILC's writable
  data (preinitialized objects, generic dictionaries, statics) 15 KB and other static data
  about 51 KB (1.2 KB of it for the SMP kernel and core 1's idle task), which leaves about
  223 KB of `malloc` heap. Runtime startup uses about 35 KB of that, the managed task's stack
  16 KB, every other thread about 9 KB (the finalizer, the thread pool's two workers (one per
  core), its gate thread, the timer thread, and the app's own), and the block of interop thunks
  that the delegate callbacks check needs 8 KB. About 122 KB is left after the checks.
  `App.csproj` saves RAM two ways. ILC's method tables (about 64 KB) and string literals
  (about 45 KB) stay in flash, because the build turns dehydration off and passes this repo's
  ILC `--readonly-method-tables` and `--readonly-string-literals`. ILC gives each literal its
  identity hash code at compile time, so hashing one doesn't write to it, but a `lock` on a
  literal writes its object header, and `flash_guard.c` makes flash read-only so that write
  faults instead of vanishing. Strings built at run time live on the GC heap, so locking on
  them works, but the compiler can't tell them apart from literals, so `App/.globalconfig`
  makes CA2002 (a `lock` or `Monitor.Enter` on anything typed as `string`) a build error. It
  doesn't catch a literal stored as `object` or a lock inside a library. The thread pool's
  hill climbing is off, since the workers it adds mostly cost RAM here. `UseSystemResourceKeys`,
  which swaps CoreLib's exception messages for resource keys (`Arg_DivideByZero`), stays off,
  because now that literals stay in flash it would only save 19 KB of flash.
- **Doubles**: the M33's FPU is single precision only, so every double precision VFP
  instruction from ILC faults, and the host's HardFault handler has the runtime do it in software (about
  2 us each with an optimized runtime build). That goes through the double routines
  `PICO_DEFAULT_DOUBLE_IMPL` picks. The default ones use the RP2350's double coprocessor and
  flush subnormals to zero, so `double.Epsilon * 4` is 0. With `compiler`, libgcc's routines
  give IEEE 754 results, but each emulated instruction takes about 15% longer, and the SDK's
  linker script runs libgcc from RAM, which costs about 9 KB. The build passes the choice to
  `App/` (`SubnormalDoubles`), so the doubles check expects whichever behavior you picked.
