#include <stdint.h>

#include "pico/time.h"

typedef int32_t (*add_callback)(int32_t a, int32_t b);

static bool on_timer(repeating_timer_t* timer)
{
    return true;
}

// Calls a C# delegate through its function pointer (an interop thunk) count times and returns
// how many results came back wrong.
//
// A repeating timer interrupts every 10 us meanwhile, on top of the 1 kHz FreeRTOS tick, so
// plenty of interrupts land in the thunk's few instructions. With only the tick, 400,000 calls
// caught a thunk that kept its data address below sp about 60% of the time.
//
// Each call also clears CONTROL.FPCA first, which tells the core this task has no FPU state.
// Then an interrupt stacks the basic 8-word frame, which overwrites the word just below sp. A
// task with FPU state gets the extended frame instead, which happens to leave that word alone,
// and the runtime's thunk stub uses the FPU, so without this only a task's first callback
// would be exposed. Nothing up the stack keeps values in FPU registers, which a task without
// FPU state doesn't get saved across a context switch.
uint32_t app_call_add_repeatedly(add_callback add, uint32_t count)
{
    repeating_timer_t timer;
    bool timing = add_repeating_timer_us(-10, on_timer, NULL, &timer);

    uint32_t wrong = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        uint32_t control;
        __asm volatile("mrs %0, control" : "=r"(control));
        control &= ~4u;
        __asm volatile("msr control, %0\n"
                       "isb\n" :: "r"(control) : "memory");

        if (add((int32_t)i, 7) != (int32_t)i + 7)
        {
            wrong++;
        }
    }

    if (timing)
    {
        cancel_repeating_timer(&timer);
    }

    return wrong;
}
