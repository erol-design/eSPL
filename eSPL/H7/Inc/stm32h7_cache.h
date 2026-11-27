#ifndef STM32H7_CACHE_H
#define STM32H7_CACHE_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* Cortex-M7 L1 cache helpers (Docs/v0.2_CACHE_MPU_CONTRACT.md). Maintenance sequences are the
 * CMSIS Core 5.6 cachel1_armv7.h functions; each API returns after DSB + ISB (ERRATA ES0392 2.1.5).
 * Cache maintenance and MPU policy belong to the caller.
 *
 * D-cache by-address APIs (rule independent of the cache state), else SPL_ERR_PARAM:
 *   addr % 32 == 0, size > 0, size % 32 == 0, addr + size <= 2^32, size <= 0x7FFFFFE0.
 * Invalidating part of a 32-byte line discards the whole line: a buffer that shares a line with
 * another variable loses that variable's newest value. Declare DMA buffers __ALIGNED(32) with a
 * length that is a multiple of 32.
 *
 * ERRATA ES0392 2.1.1 (caller): with the MPU off (and in HardFault/NMI, HFNMIENA = 0) the default
 * map is write-through in 0x00000000-0x1FFFFFFF and 0x80000000-0x9FFFFFFF (RM0433 Table 7): keep
 * stack, .data/.bss and ISR data out of these ranges. */

#ifdef __cplusplus
extern "C"
{
#endif

#define CACHE_LINE_SIZE 32U
#define CACHE_BY_ADDR_MAX_SIZE 0x7FFFFFE0U /* CMSIS by-address size is int32_t */

/* SPL_ERR_STATE when already enabled (CMSIS returns silently). */
/* Level: STATE[F] */
SPL_Status CACHE_EnableICache(void);
/* Already disabled: SPL_OK without a write. */
/* Level: - */
SPL_Status CACHE_DisableICache(void);
/* Level: - */
SPL_Status CACHE_InvalidateICache(void);
/* No alignment required (an extra invalidated instruction line loses no data). */
/* Level: PARAM[F] */
SPL_Status CACHE_InvalidateICacheByAddr(volatile void *addr, uint32_t size);

/* SPL_ERR_STATE when already enabled, or when CACR.FORCEWT or CACR.SIWT is set (ERRATA ES0392
 * 2.1.1: they make cacheable memory write-through). The library never writes CACR. */
/* Level: STATE[F,r] */
SPL_Status CACHE_EnableDCache(void);
/* DC = 0: SPL_OK without a write. DC = 1: PRIMASK must be 1 (else SPL_ERR_STATE): no memory write
 * may happen between CCR.DC = 0 and the end of the clean+invalidate loop. */
/* Level: STATE[F] */
SPL_Status CACHE_DisableDCache(void);
/* Level: - */
SPL_Status CACHE_CleanDCache(void);
/* SPL_ERR_STATE while the D-cache is enabled (would discard the stack and every dirty line). */
/* Level: STATE[F] */
SPL_Status CACHE_InvalidateDCache(void);
/* Level: - */
SPL_Status CACHE_CleanInvalidateDCache(void);
/* Level: PARAM[F] */
SPL_Status CACHE_CleanDCacheByAddr(volatile void *addr, uint32_t size);
/* Level: PARAM[F] */
SPL_Status CACHE_InvalidateDCacheByAddr(volatile void *addr, uint32_t size);
/* Level: PARAM[F] */
SPL_Status CACHE_CleanInvalidateDCacheByAddr(volatile void *addr, uint32_t size);
/* Level: PARAM[F] */
SPL_Status CACHE_GetEnabled(uint32_t *icache_on, uint32_t *dcache_on);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_CACHE_H */
