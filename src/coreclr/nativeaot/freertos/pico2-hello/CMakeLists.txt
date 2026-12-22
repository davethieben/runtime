# Minimal Raspberry Pi Pico 2 (RP2350) app that links an ILC-compiled managed object with
# the FreeRTOS NativeAOT runtime libraries and runs managed Main in a FreeRTOS task.
#
# This is a standalone Pico SDK project, not part of the runtime build. Configure it with:
#   cmake -G Ninja -S . -B build
# It needs PICO_SDK_PATH and FREERTOS_KERNEL_PATH (Raspberry Pi's FreeRTOS-Kernel fork,
# which has the RP2350_ARM_NTZ port) set in the environment or on the command line, and the
# dotnet CLI on PATH to compile the C# app in ./App. The App build also builds ILC from this
# repo, which takes a few minutes the first time (see App/App.csproj).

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

if(NOT MANAGED_OBJECT)
    find_program(DOTNET_EXECUTABLE dotnet)
    if(NOT DOTNET_EXECUTABLE)
        message(FATAL_ERROR "dotnet isn't on PATH; install the .NET SDK or set MANAGED_OBJECT")
    endif()

    # IlcObject (see App/App.csproj) builds this repo's ILC and CoreLib and stops after ILC
    # writes App.o. CoreLib compiles in the runtime's AsmOffsets.cs, so it gets rebuilt when
    # that changes. Otherwise this command only reruns when the App's own files change, so
    # after changing ILC or CoreLib, touch App/App.csproj to rebuild them and App.o.
    set(APP_DIR ${CMAKE_CURRENT_LIST_DIR}/App)
    set(MANAGED_OBJECT ${APP_DIR}/obj/Release/net10.0/linux-arm/native/App.o)
    file(GLOB APP_SOURCES CONFIGURE_DEPENDS ${APP_DIR}/*.cs ${APP_DIR}/*.csproj)
    add_custom_command(
        OUTPUT ${MANAGED_OBJECT}
        COMMAND ${DOTNET_EXECUTABLE} msbuild -restore -t:IlcObject
                -p:RuntimeIdentifier=linux-arm -p:Configuration=Release -p:_IsPublishing=true
                -p:SubnormalDoubles=${SUBNORMAL_DOUBLES} -p:NativeAotLibDir=${NATIVEAOT_LIB_DIR}
        WORKING_DIRECTORY ${APP_DIR}
        DEPENDS ${APP_SOURCES} ${NATIVEAOT_LIB_DIR}/nativeaot/Runtime/Full/AsmOffsets.cs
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

# The bootstrapper defines main(), which the Pico SDK's crt0 also wants. Rename it so the
# FreeRTOS task can call it after the scheduler starts.
set(BOOTSTRAPPER_SOURCE ${REPO_ROOT}/src/coreclr/nativeaot/Bootstrap/main.cpp)
set_source_files_properties(${BOOTSTRAPPER_SOURCE} PROPERTIES COMPILE_DEFINITIONS main=nativeaot_main)

# Bytes the GC gets. 224 KB is what a 128 KB small object segment needs, with its large and
# pinned object segments, the GC's tables and the handle table; anything between that and
# 416 KB (a 256 KB segment) goes unused (see get_valid_segment_size in gc.cpp). Raise it on
# boards with more RAM or PSRAM (and set NATIVEAOT_GC_HEAP_SECTION to place it there; see
# PalFreeRTOSGlue.c).
set(NATIVEAOT_GC_HEAP_SIZE 229376 CACHE STRING "GC heap size in bytes")

set(NATIVEAOT_FREERTOS_DIR ${REPO_ROOT}/src/coreclr/nativeaot/Runtime/freertos)

add_executable(pico2_hello
    main.cpp
    app_callback.c
    app_gpio.c
    crash_log.c
    fault_handler.c
    flash_guard.c
    rom_guard.c
    stdio_input.c
    ${BOOTSTRAPPER_SOURCE}
    # Compiled here, not in the runtime library, so it sees this app's FreeRTOSConfig.h.
    ${NATIVEAOT_FREERTOS_DIR}/PalFreeRTOSGlue.c
    ${MANAGED_OBJECT_FIXED}
)

target_include_directories(pico2_hello PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${NATIVEAOT_FREERTOS_DIR})
target_compile_definitions(pico2_hello PRIVATE NATIVEAOT_GC_HEAP_SIZE=${NATIVEAOT_GC_HEAP_SIZE})
# The runtime's libstdc++compat (linked below) provides new and delete instead.
target_compile_definitions(pico2_hello PRIVATE PICO_CXX_DISABLE_ALLOCATION_OVERRIDES=1)
# The SDK's malloc panics when it runs out by default. The runtime checks for null instead, so
# running out turns into an OutOfMemoryException (from Thread.Start, say).
target_compile_definitions(pico2_hello PRIVATE PICO_MALLOC_PANIC=0)
# main.cpp's __malloc_lock guards malloc instead of the SDK's mutex (see the comment there).
target_compile_definitions(pico2_hello PRIVATE PICO_USE_MALLOC_MUTEX=0)
target_compile_options(pico2_hello PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)

target_link_libraries(pico2_hello
    pico_stdlib
    pico_bootrom
    pico_multicore
    hardware_flash
    FreeRTOS-Kernel
    FreeRTOS-Kernel-Heap3
    ${NATIVEAOT_LIB_DIR}/nativeaot/Runtime/Full/libRuntime.WorkstationGC.a
    ${NATIVEAOT_LIB_DIR}/nativeaot/Runtime/Full/libstandalonegc-disabled.a
    ${NATIVEAOT_LIB_DIR}/shared_minipal/libaotminipal.a
    # Exception-free nothrow new/delete. Without it libstdc++'s versions pull in libgcc's
    # unwinder, which clashes with the libunwind the runtime uses for stack walking.
    ${NATIVEAOT_LIB_DIR}/nativeaot/Bootstrap/base/libstdc++compat.a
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
