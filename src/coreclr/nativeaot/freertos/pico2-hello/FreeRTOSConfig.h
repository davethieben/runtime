#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

// Both cores run the scheduler, but every task this app starts stays on core 0: main.cpp pins
// Main's task there, the runtime's tasks inherit that (PalFreeRTOSGlue.c), and so does the
// timer task. The runtime still suspends threads for a GC as if there were one core, so core 1
// runs only its idle task until that changes (see the status doc's multi-core plan). The rest
// of the app already handles both cores: main.cpp locks core 1 out of the bootrom and flash
// like core 0, and the crash log saves from either core.
#define configNUMBER_OF_CORES                   2
#define configTICK_CORE                         0
#define configUSE_CORE_AFFINITY                 1
#define configTIMER_SERVICE_TASK_CORE_AFFINITY  (1 << 0)
#define configRUN_MULTIPLE_PRIORITIES           0

#define configUSE_PREEMPTION                    1
#define configUSE_TICKLESS_IDLE                 0
#define configTICK_RATE_HZ                      ((TickType_t)1000)
#define configMAX_PRIORITIES                    8
#define configMINIMAL_STACK_SIZE                ((configSTACK_DEPTH_TYPE)256)
#define configSTACK_DEPTH_TYPE                  uint32_t
#define configMAX_TASK_NAME_LEN                 16
#define configTICK_TYPE_WIDTH_IN_BITS           TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD                 1
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             1
#define configUSE_COUNTING_SEMAPHORES           1
#define configQUEUE_REGISTRY_SIZE               0
#define configUSE_TASK_NOTIFICATIONS            1
#define configUSE_TIME_SLICING                  1
#define configUSE_NEWLIB_REENTRANT              0
#define configENABLE_BACKWARD_COMPATIBILITY     0
#define configNUM_THREAD_LOCAL_STORAGE_POINTERS 4    // slot 0 holds the runtime's emulated TLS
#define configRECORD_STACK_HIGH_ADDRESS         1    // the runtime reads task stack bounds

// heap_3 wraps newlib malloc, so the runtime and FreeRTOS share one heap.
#define configSUPPORT_DYNAMIC_ALLOCATION        1
// Static allocation has to be on too. Without it, the RP2350 port's pre-main constructor
// allocates an event group, and allocating before the scheduler starts leaves interrupts
// masked until the first task runs. USB never enumerates during stdio_init_all() then.
#define configSUPPORT_STATIC_ALLOCATION         1
#define configKERNEL_PROVIDED_STATIC_MEMORY     1    // idle and timer task memory

#define configUSE_IDLE_HOOK                     0
#define configUSE_PASSIVE_IDLE_HOOK             0    // core 1's idle task, with SMP
#define configUSE_TICK_HOOK                     0
#define configCHECK_FOR_STACK_OVERFLOW          2
#define configUSE_MALLOC_FAILED_HOOK            0
#define configUSE_DAEMON_TASK_STARTUP_HOOK      0
#define configGENERATE_RUN_TIME_STATS           0
#define configUSE_TRACE_FACILITY                1    // needed for vTaskGetInfo
#define configUSE_STATS_FORMATTING_FUNCTIONS    0

#define configUSE_TIMERS                        1
#define configTIMER_TASK_PRIORITY               (configMAX_PRIORITIES - 1)
#define configTIMER_QUEUE_LENGTH                10
#define configTIMER_TASK_STACK_DEPTH            1024

// Required as-is by the RP2350_ARM_NTZ port: one privilege level, secure state only.
#define configENABLE_MPU                        0
#define configENABLE_TRUSTZONE                  0
#define configRUN_FREERTOS_SECURE_ONLY          1
#define configENABLE_FPU                        1
#define configMAX_SYSCALL_INTERRUPT_PRIORITY    16

#define configSUPPORT_PICO_SYNC_INTEROP         1
#define configSUPPORT_PICO_TIME_INTEROP         1

#define configASSERT(x)                         if (!(x)) { __asm volatile("bkpt #0"); for (;;) {} }

#define INCLUDE_vTaskPrioritySet                1
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_vTaskDelayUntil                 1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetIdleTaskHandle          1
#define INCLUDE_eTaskGetState                   1
#define INCLUDE_xTimerPendFunctionCall          1
#define INCLUDE_xTaskAbortDelay                 1
#define INCLUDE_xTaskGetHandle                  1
#define INCLUDE_xTaskResumeFromISR              1
#define INCLUDE_xQueueGetMutexHolder            1

#endif // FREERTOS_CONFIG_H
