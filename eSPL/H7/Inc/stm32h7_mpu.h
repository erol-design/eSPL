#ifndef STM32H7_MPU_H
#define STM32H7_MPU_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* Armv7-M MPU helpers (Docs/v0.2_CACHE_MPU_CONTRACT.md). No static state, no waits.
 *
 * ERRATA ES0392 2.1.2: region 0 is the library background region. MPU_Enable writes it on every
 * call as the whole 4 GB, XN, AP = no access, Strongly-ordered (RASR0 = 0x1000003F, RBAR0 = 0) and
 * enables the MPU with PRIVDEFENA = 0, HFNMIENA = 0. User regions are 1..N-1 (N = MPU_TYPE.DREGION,
 * read at run time); the higher number wins on overlap. Map every area in use (code, stack, data,
 * vector table, peripherals): an unmapped access faults (MemManage, or HardFault while
 * SHCSR.MEMFAULTENA = 0; this library never writes SHCSR).
 *
 * ERRATA ES0392 2.1.1: there is no write-through memory type; Normal memory is never shareable
 * (shared + CACR.SIWT would be write-through).
 *
 * State rules: regions change only while the MPU is disabled; MPU_Enable/MPU_Disable need the
 * D-cache off (attribute change with cached lines). Run-time reconfiguration (thread context):
 *   __disable_irq(); CACHE_DisableDCache(); MPU_Disable(); MPU_ConfigRegion(...); MPU_Enable();
 *   CACHE_EnableDCache(); __enable_irq();
 * Fault recovery: with HFNMIENA = 0 the HardFault handler already runs without the MPU; do not
 * touch the MPU there. Log CFSR/MMFAR/HFSR/stacked PC to RAM, reset, fix the table at start-up. */

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum
{
    MPU_MEM_STRONGLY_ORDERED = 0,    /* TEX 000 S 1 C 0 B 0, execute never */
    MPU_MEM_DEVICE = 1,              /* shareable Device, TEX 000 S 1 C 0 B 1, execute never */
    MPU_MEM_NORMAL_NONCACHEABLE = 2, /* TEX 001 S 0 C 0 B 0 (DMA buffers) */
    MPU_MEM_NORMAL_WBWA = 3          /* TEX 001 S 0 C 1 B 1, write-back read/write allocate */
} MPU_MemTypeDef;

typedef enum
{
    MPU_AP_NONE = ARM_MPU_AP_NONE,
    MPU_AP_PRIV_RW = ARM_MPU_AP_PRIV,
    MPU_AP_PRIV_RW_USER_RO = ARM_MPU_AP_URO,
    MPU_AP_FULL = ARM_MPU_AP_FULL,
    MPU_AP_PRIV_RO = ARM_MPU_AP_PRO,
    MPU_AP_RO = ARM_MPU_AP_RO
} MPU_AccessTypeDef;

typedef struct
{
    uint32_t number;          /* 1..N-1; 0 = library background region -> SPL_ERR_PARAM */
    uint32_t base;            /* aligned to the region size */
    uint32_t size;            /* ARM_MPU_REGION_SIZE_32B .. ARM_MPU_REGION_SIZE_4GB (0x04..0x1F) */
    uint32_t srd;             /* sub-region disable 0..0xFE; 0 below 256 bytes */
    MPU_MemTypeDef type;      /* no write-through type (ERRATA ES0392 2.1.1) */
    MPU_AccessTypeDef access; /* WBWA with NONE / PRIV_RW / PRIV_RO -> PARAM (ES0392 2.1.2) */
    uint32_t execute;         /* 0 = XN, 1 = instruction fetch allowed (Normal only) */
} MPU_RegionTypeDef;

/* RASR of the background region 0 (ES0392 2.1.2): ENABLE 1, SIZE 31, SRD 0, XN 1, AP 000,
 * TEX 000, C 0, B 0 (S not given by the erratum: 0). */
#define MPU_RASR0_BACKGROUND                                                                       \
    ((uint32_t)ARM_MPU_RASR_EX(1U, ARM_MPU_AP_NONE, ARM_MPU_ACCESS_(0U, 0U, 0U, 0U), 0U,           \
                               ARM_MPU_REGION_SIZE_4GB))

/* Level: PARAM[F] UNSUPPORTED[r] */
SPL_Status MPU_GetRegionCount(uint32_t *count);
/* MPU must be disabled. Normal types must not overlap 0x40000000-0x5FFFFFFF (peripherals stay
 * Device); the check uses the inclusive end base + (2U << size) - 1U, valid up to 4 GB. */
/* Level: PARAM[F,r] STATE[F] UNSUPPORTED[r] */
SPL_Status MPU_ConfigRegion(const MPU_RegionTypeDef *cfg);
/* Level: PARAM[F] STATE[F] UNSUPPORTED[r] */
SPL_Status MPU_DisableRegion(uint32_t number);
/* Level: STATE[F] UNSUPPORTED[r] */
SPL_Status MPU_Enable(void);
/* Already disabled: SPL_OK without a write. Default map (RM0433 Table 7) applies afterwards. */
/* Level: STATE[F] */
SPL_Status MPU_Disable(void);
/* Level: PARAM[F] UNSUPPORTED[r] */
SPL_Status MPU_IsEnabled(uint32_t *enabled);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_MPU_H */
