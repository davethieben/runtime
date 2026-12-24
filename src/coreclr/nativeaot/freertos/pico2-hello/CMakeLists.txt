# Minimal Raspberry Pi Pico 2 (RP2350) app that links an ILC-compiled managed object with
# the FreeRTOS NativeAOT runtime libraries and runs managed Main in a FreeRTOS task.
#
# This is a standalone Pico SDK project, not part of the runtime build. Configure it with:
#   cmake -G Ninja -S . -B build
# It needs PICO_SDK_PATH and FREERTOS_KERNEL_PATH (Raspberry Pi's FreeRTOS-Kernel fork,
# which has the RP2350_ARM_NTZ port) set in the environment or on the command line, and the
# dotnet CLI on PATH to compile the C# app in ./App and lay out the FreeRTOS packages
# (../pkg). The package builds build ILC and CoreLib from this repo, which takes a few minutes
# the first time.

cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2)
set(PICO_PLATFORM rp2350-arm-s)
# ILC passes floats in VFP registers, so everything has to use the hard-float ABI.
set(PICO_HARD_FLOAT_ABI 1)

include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)
include($ENV{FREERTOS_KERNEL_PATH}/portable/ThirdParty/GCC/RP2350_ARM_NTZ/FreeRTOS_Kernel_import.cmake)

project(pico2_hello C CXX ASM)
pico_sdk_init()

set(REPO_ROOT ${CMAKE_CURRENT_LIST_DIR}/../../../../..)
set(NATIVEAOT_LIB_DIR ${REPO_ROOT}/artifacts/obj/coreclr/freertos.arm.Debug
    CACHE PATH "Build folder of the FreeRTOS NativeAOT runtime libraries")
set(NATIVEAOT_RUNTIME_DIR "" CACHE PATH
    "Unpacked FreeRTOS runtime package; leave empty to lay one out from NATIVEAOT_LIB_DIR")
set(NATIVEAOT_ILC_DIR "" CACHE PATH
    "Unpacked FreeRTOS ILC package for this host; leave empty to lay one out from this repo")
set(MANAGED_OBJECT "" CACHE FILEPATH "ILC output object for linux-arm; leave empty to build ./App")

# Doubles in C code, and the runtime's emulation of the double precision VFP instructions ILC
# emits (the M33's FPU is single precision only), use the SDK's double routines. The default
# ones run on the RP2350's double coprocessor and flush subnormals to zero. If you need IEEE 754
# subnormals, configure with -DPICO_DEFAULT_DOUBLE_IMPL=compiler to get libgcc's routines
# instead: about 15% slower per emulated instruction and about 9 KB more RAM, since the SDK's
# linker script runs libgcc from RAM. The App's doubles check expects whichever one you pick.
if(PICO_DEFAULT_DOUBLE_IMPL MATCHES "compiler$")
    set(SUBNORMAL_DOUBLES true)
else()
    set(SUBNORMAL_DOUBLES false)
endif()

if(NOT MANAGED_OBJECT OR NOT NATIVEAOT_RUNTIME_DIR)
    find_program(DOTNET_EXECUTABLE dotnet)
    if(NOT DOTNET_EXECUTABLE)
        message(FATAL_ERROR "dotnet isn't on PATH; install the .NET SDK, or set MANAGED_OBJECT and NATIVEAOT_RUNTIME_DIR")
    endif()
endif()

# The runtime comes in the layout of the FreeRTOS runtime package (../pkg): CoreLib, the
# runtime's static libraries and the bootstrapper object in sdk/, and in glue/ and host/ the
# source this app compiles against its own FreeRTOSConfig.h. Unless NATIVEAOT_RUNTIME_DIR names an unpacked
# package, the package project lays one out here from NATIVEAOT_LIB_DIR on every build. That
# rebuilds CoreLib when its source or the runtime's AsmOffsets.cs changed, and takes about 10 s
# when nothing did. It only touches files that changed, so the steps below only rerun when
# something did.
if(NATIVEAOT_RUNTIME_DIR)
    set(RUNTIME_DIR ${NATIVEAOT_RUNTIME_DIR})
else()
    set(RUNTIME_DIR ${CMAKE_CURRENT_BINARY_DIR}/nativeaot-runtime)
endif()
set(RUNTIME_ASSEMBLIES
    System.Private.CoreLib.dll System.Private.TypeLoader.dll
    System.Private.Reflection.Execution.dll System.Private.StackTraceMetadata.dll)
list(TRANSFORM RUNTIME_ASSEMBLIES PREPEND ${RUNTIME_DIR}/sdk/)
# libstdc++compat.a has exception-free nothrow new and delete. Without it libstdc++'s versions
# pull in libgcc's unwinder, which clashes with the libunwind the runtime uses for stack walking.
set(RUNTIME_LIBRARIES
    libRuntime.WorkstationGC.a libstandalonegc-disabled.a libaotminipal.a libstdc++compat.a)
list(TRANSFORM RUNTIME_LIBRARIES PREPEND ${RUNTIME_DIR}/sdk/)
# The runtime build renames the bootstrapper's main() to nativeaot_main, which the host calls
# from a FreeRTOS task once the scheduler is running.
set(RUNTIME_BOOTSTRAPPER ${RUNTIME_DIR}/sdk/libbootstrapper.o)
set(RUNTIME_GLUE ${RUNTIME_DIR}/glue/PalFreeRTOSGlue.c)
# The C host: the task that runs managed Main, the malloc lock and the HardFault handler, which
# call this board's hooks in main.c and fault_handler.c.
set(RUNTIME_HOST ${RUNTIME_DIR}/host/managed_main.cpp ${RUNTIME_DIR}/host/hardfault.c)

if(NOT NATIVEAOT_RUNTIME_DIR)
    # It runs in the package's folder so dotnet uses the SDK the repo's global.json asks for.
    add_custom_target(nativeaot_runtime
        COMMAND ${DOTNET_EXECUTABLE} build NativeAOT.Runtime.freertos-arm.csproj
                -nologo -v:q -p:NativeAotLibDir=${NATIVEAOT_LIB_DIR} -p:LayoutDir=${RUNTIME_DIR}/
                -p:CMakeCommand=${CMAKE_COMMAND}
        WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/../pkg
        BYPRODUCTS ${RUNTIME_ASSEMBLIES} ${RUNTIME_LIBRARIES} ${RUNTIME_BOOTSTRAPPER} ${RUNTIME_GLUE}
                   ${RUNTIME_DIR}/glue/PalFreeRTOS.h ${RUNTIME_HOST} ${RUNTIME_DIR}/host/nativeaot_host.h
                   ${RUNTIME_DIR}/build/NativeAOT.Runtime.freertos-arm.props
        COMMENT "Laying out the FreeRTOS runtime package"
        VERBATIM)
endif()

if(NOT MANAGED_OBJECT)
    # ILC comes in the layout of the FreeRTOS ILC package for this host (../pkg). Unless
    # NATIVEAOT_ILC_DIR names an unpacked package, the package project builds this repo's ILC
    # and lays the package out here on every build, which takes about 6 s when ILC didn't change.
    if(NATIVEAOT_ILC_DIR)
        set(ILC_DIR ${NATIVEAOT_ILC_DIR})
    else()
        set(ILC_DIR ${CMAKE_CURRENT_BINARY_DIR}/nativeaot-ilc)
        add_custom_target(nativeaot_ilc
            COMMAND ${DOTNET_EXECUTABLE} build NativeAOT.ILCompiler.freertos.csproj
                    -nologo -v:q -p:LayoutDir=${ILC_DIR}/
            WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/../pkg
            BYPRODUCTS ${ILC_DIR}/tools/ilc.dll
            COMMENT "Laying out the FreeRTOS ILC package"
            VERBATIM)
    endif()

    # IlcObject (see App/App.csproj) stops after ILC writes App.o. This command reruns when the
    # App's own files, ILC, or the runtime package's CoreLib change. ilc.dll stands in for all
    # of ILC, because it gets rebuilt whenever any of ILC's assemblies does.
    set(APP_DIR ${CMAKE_CURRENT_LIST_DIR}/App)
    set(MANAGED_OBJECT ${APP_DIR}/obj/Release/net10.0/linux-arm/native/App.o)
    file(GLOB APP_SOURCES CONFIGURE_DEPENDS ${APP_DIR}/*.cs ${APP_DIR}/*.csproj)
    add_custom_command(
        OUTPUT ${MANAGED_OBJECT}
        COMMAND ${DOTNET_EXECUTABLE} msbuild -restore -t:IlcObject
                -p:RuntimeIdentifier=linux-arm -p:Configuration=Release -p:_IsPublishing=true
                -p:SubnormalDoubles=${SUBNORMAL_DOUBLES} -p:FreeRTOSIlcDir=${ILC_DIR}/
                -p:FreeRTOSRuntimeDir=${RUNTIME_DIR}/
        WORKING_DIRECTORY ${APP_DIR}
        DEPENDS ${APP_SOURCES} ${ILC_DIR}/tools/ilc.dll ${RUNTIME_ASSEMBLIES}
                $<TARGET_NAME_IF_EXISTS:nativeaot_ilc> $<TARGET_NAME_IF_EXISTS:nativeaot_runtime>
        COMMENT "Compiling App with ILC"
        VERBATIM)
endif()

# ILC tags its object as arm7tdmi (ARMv4T), and ld refuses to merge that with ARMv8-M.
# The code itself is Thumb-2, so swap in the attributes of an object built with our flags.
# (Removing the section doesn't work: ILC's debug info has relocations against it.)
set(MANAGED_OBJECT_FIXED ${CMAKE_CURRENT_BINARY_DIR}/managed_app.o)
add_library(cpu_attributes OBJECT cpu_attributes.c)
# ILC uses 4-byte enums (Linux ABI), so the copied attributes should say so too.
target_compile_options(cpu_attributes PRIVATE -fno-short-enums)
# (The dump gets a throwaway output file; without one objcopy rewrites the input object, and
# ninja then rebuilds it on every run.)
add_custom_command(
    OUTPUT ${MANAGED_OBJECT_FIXED}
    COMMAND ${CMAKE_OBJCOPY} --dump-section .ARM.attributes=cpu_attributes.bin $<TARGET_OBJECTS:cpu_attributes> cpu_attributes_unused.o
    COMMAND ${CMAKE_OBJCOPY} --update-section .ARM.attributes=cpu_attributes.bin ${MANAGED_OBJECT} ${MANAGED_OBJECT_FIXED}
    DEPENDS ${MANAGED_OBJECT} cpu_attributes $<TARGET_OBJECTS:cpu_attributes>
    VERBATIM)

# Bytes the GC gets. 224 KB is what a 128 KB small object segment needs, with its large and
# pinned object segments, the GC's tables and the handle table; anything between that and
# 416 KB (a 256 KB segment) goes unused (see get_valid_segment_size in gc.cpp). Raise it on
# boards with more RAM or PSRAM (and set NATIVEAOT_GC_HEAP_SECTION to place it there; see
# PalFreeRTOSGlue.c).
set(NATIVEAOT_GC_HEAP_SIZE 229376 CACHE STRING "GC heap size in bytes")

add_executable(pico2_hello
    main.c
    app_callback.c
    app_gpio.c
    crash_log.c
    fault_handler.c
    flash_guard.c
    rom_guard.c
    stdio_input.c
    ${RUNTIME_BOOTSTRAPPER}
    # Compiled here, not in the runtime library, so they see this app's FreeRTOSConfig.h.
    ${RUNTIME_GLUE}
    ${RUNTIME_HOST}
    ${MANAGED_OBJECT_FIXED}
)
if(TARGET nativeaot_runtime)
    add_dependencies(pico2_hello nativeaot_runtime)
endif()

target_include_directories(pico2_hello PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${RUNTIME_DIR}/glue ${RUNTIME_DIR}/host)
target_compile_definitions(pico2_hello PRIVATE NATIVEAOT_GC_HEAP_SIZE=${NATIVEAOT_GC_HEAP_SIZE})
# The runtime's libstdc++compat (linked below) provides new and delete instead.
target_compile_definitions(pico2_hello PRIVATE PICO_CXX_DISABLE_ALLOCATION_OVERRIDES=1)
# The SDK's malloc panics when it runs out by default. The runtime checks for null instead, so
# running out turns into an OutOfMemoryException (from Thread.Start, say).
target_compile_definitions(pico2_hello PRIVATE PICO_MALLOC_PANIC=0)
# The host's __malloc_lock guards malloc instead of the SDK's mutex (see host/managed_main.cpp).
target_compile_definitions(pico2_hello PRIVATE PICO_USE_MALLOC_MUTEX=0)
target_compile_options(pico2_hello PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)

target_link_libraries(pico2_hello
    pico_stdlib
    pico_bootrom
    pico_multicore
    hardware_flash
    FreeRTOS-Kernel
    FreeRTOS-Kernel-Heap3
    ${RUNTIME_LIBRARIES}
)

# The runtime and the ILC object use 4-byte enums (see toolchain.freertos-windows.cmake);
# the SDK, newlib and this app's C code use arm-none-eabi's variable-size enums. No enum
# crosses between the two (PalFreeRTOS.h and the libc calls don't use any), so ld's
# per-object warning about the mix is just noise.
target_link_options(pico2_hello PRIVATE -Wl,--no-enum-size-warning)

# The bootrom stays locked while managed code runs (rom_guard.h), so the SDK functions that
# use it from a task are wrapped to open it around the call, and FreeRTOS's PendSV handler is
# wrapped to lock it again after an interrupt handler needed it (rom_guard.c).
foreach(FUNCTION
        flash_range_erase flash_range_program flash_flush_cache flash_do_cmd_cs flash_get_unique_id
        rom_reset_usb_boot rom_reset_usb_boot_extra tud_task_ext PendSV_Handler)
    target_link_options(pico2_hello PRIVATE "LINKER:--wrap=${FUNCTION}")
endforeach()

# The SDK's per_thread mode keeps one TLS block per core, not per FreeRTOS task, and defines
# its own __emutls_get_address. In global mode it leaves that to us, and PalFreeRTOSGlue.c
# provides a per-task version.
pico_set_thread_local_implementation(pico2_hello global)

# USB serial drops anything printed before a host opens the port, so wait up to 15 s for one.
target_compile_definitions(pico2_hello PRIVATE PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=15000)

pico_enable_stdio_usb(pico2_hello 1)
pico_enable_stdio_uart(pico2_hello 1)
pico_add_extra_outputs(pico2_hello)
