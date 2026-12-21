#include "flash_guard.h"

#include "hardware/structs/mpu.h"
#include "hardware/sync.h"

#define FLASH_GUARD_REGION 0u

// MAIR attribute 0: normal memory, write-through, read-allocate. That's what the default memory
// map gives this address range, so only the access permissions change.
#define FLASH_GUARD_MEMORY_ATTRIBUTES 0xAAu

// AP = 0b11: read-only at any privilege level. XN stays clear, since code runs from here.
#define MPU_RBAR_AP_READ_ONLY (3u << M33_MPU_RBAR_AP_LSB)

// RLAR holds the address of the region's last 32-byte block.
#define MPU_RLAR_LIMIT(end) ((end) - 32u)

void flash_guard_lock(void)
{
    mpu_hw->ctrl = 0;
    __dsb();
    __isb();

    mpu_hw->mair[0] = FLASH_GUARD_MEMORY_ATTRIBUTES;
    mpu_hw->rnr = FLASH_GUARD_REGION;
    mpu_hw->rbar = FLASH_GUARD_BASE | MPU_RBAR_AP_READ_ONLY;
    mpu_hw->rlar = MPU_RLAR_LIMIT(FLASH_GUARD_END) | M33_MPU_RLAR_EN_BITS;
    mpu_hw->ctrl = M33_MPU_CTRL_PRIVDEFENA_BITS | M33_MPU_CTRL_ENABLE_BITS;
    __dsb();
    __isb();
}
