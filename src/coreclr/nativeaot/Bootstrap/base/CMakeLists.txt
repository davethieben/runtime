project(bootstrapper)

set(SOURCES
    ../main.cpp
)

add_library(bootstrapper OBJECT ${SOURCES})
set_target_properties(bootstrapper PROPERTIES OUTPUT_NAME bootstrapper)

if (CLR_CMAKE_HOST_FREERTOS)
  # On FreeRTOS the board's startup code calls main() and has to start the scheduler before
  # any managed code runs, so the app's own main() starts it and calls this from a task.
  target_compile_definitions(bootstrapper PRIVATE main=nativeaot_main)
  # The image runs where it's linked, and position-independent code would put the
  # bootstrapper's function table and GOT entries in RAM instead of flash.
  set_target_properties(bootstrapper PROPERTIES POSITION_INDEPENDENT_CODE OFF)
endif()

install_bootstrapper_object(bootstrapper aotsdk)

if (CLR_CMAKE_HOST_UNIX OR CLR_CMAKE_HOST_FREERTOS)
  add_library(stdc++compat STATIC ../stdcppshim.cpp)
  install_static_library(stdc++compat aotsdk nativeaot)
endif()
