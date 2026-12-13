// Keeps core 0 out of the RP2350 bootrom, so null dereferences in managed code fault (the
// bootrom sits at address 0, and NativeAOT counts on reads there faulting; see
// fault_handler.c). Native code that needs the bootrom opens it around the call:
//
//     rom_guard_state_t state = rom_guard_begin();
//     ... call into the bootrom ...
//     rom_guard_end(state);
//
// Interrupts stay off in between, so no managed code can run while the bootrom is open. The
// SDK's flash and BOOTSEL reboot functions and TinyUSB's task are already wrapped this way
// (rom_guard.c). Any other bootrom access from a task while it's locked faults, and the crash
// log says so.
//
// Interrupt handlers don't need to do anything: managed code only runs in tasks, so when an
// interrupt handler touches the locked bootrom, the fault handler opens it and it's locked
// again before the core returns to a task (rom_guard_open_from_interrupt).

#ifndef ROM_GUARD_H
#define ROM_GUARD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The RP2350 bootrom: 32 KB at address 0.
#define ROM_GUARD_ROM_END 0x8000u

typedef struct
{
    uint32_t interrupts;
    uint32_t rom_access;
} rom_guard_state_t;

void rom_guard_lock(void);
rom_guard_state_t rom_guard_begin(void);
void rom_guard_end(rom_guard_state_t state);

// For the fault handler, when an interrupt handler hit the locked bootrom. Opens it and pends
// PendSV, whose handler (wrapped in rom_guard.c) locks it again before any task runs.
void rom_guard_open_from_interrupt(void);

#ifdef __cplusplus
}
#endif

#endif // ROM_GUARD_H
