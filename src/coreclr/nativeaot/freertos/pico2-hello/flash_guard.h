// Makes flash read-only for a core, so a write to it faults instead of vanishing. The RP2350's
// XIP controller drops writes to flash addresses without any error, and ILC puts MethodTables
// and string literals in flash (see App/App.csproj), so a runtime write to one would otherwise
// be lost without a trace. Locking on a string literal is one such write, because the lock
// state goes in the literal's object header. The fault handler names the cause in the crash
// log (fault_handler.c).
//
// flash_guard_lock uses MPU region 0 and keeps the default memory map everywhere else. The
// SDK's flash functions keep working: they program flash through the QMI, not by writing to
// these addresses. Each core has its own MPU, so main.cpp locks both of them.

#ifndef FLASH_GUARD_H
#define FLASH_GUARD_H

#ifdef __cplusplus
extern "C" {
#endif

// The cached XIP window, where the linker puts code and read-only data.
#define FLASH_GUARD_BASE 0x10000000u
#define FLASH_GUARD_END  0x11000000u

void flash_guard_lock(void);

#ifdef __cplusplus
}
#endif

#endif
