/* Cortex-M7 L1 cache helpers (Docs/v0.2_CACHE_MPU_CONTRACT.md). No static state, no waits.
 * Every maintenance sequence is a CMSIS cachel1_armv7.h function: it ends with DSB + ISB after the
 * last maintenance write (ERRATA ES0392 2.1.5); no extra barrier here. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_cache.h"

/* 1 when [addr, addr + size) does not fit below 2^32 (size >= 1). addr + size == 2^32 is allowed.
 */
static uint32_t CACHE_Overflows(uint32_t addr, uint32_t size)
{
    return ((size - 1U) > (0xFFFFFFFFU - addr)) ? 1U : 0U;
}

/* D-cache by-address rule (contract "cache line and alignment rule"). No hardware access. */
static SPL_Status CACHE_CheckDRange(volatile void *addr, uint32_t size)
{
    uint32_t a = (uint32_t)(uintptr_t)addr;

    SPL_REQUIRE((a % CACHE_LINE_SIZE) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(size != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((size % CACHE_LINE_SIZE) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(size <= CACHE_BY_ADDR_MAX_SIZE, SPL_ERR_PARAM);
    SPL_REQUIRE(CACHE_Overflows(a, size) == 0U,
                SPL_ERR_PARAM); /* misaligned or line-sharing buffer: never widened silently */
    return SPL_OK;
}

SPL_Status CACHE_EnableICache(void)
{
    SPL_REQUIRE((SCB->CCR & SCB_CCR_IC_Msk) == 0U, SPL_ERR_STATE);
    SCB_EnableICache();
    return SPL_OK;
}

SPL_Status CACHE_DisableICache(void)
{
    if ((SCB->CCR & SCB_CCR_IC_Msk) == 0U)
    {
        return SPL_OK;
    }
    SCB_DisableICache();
    return SPL_OK;
}

SPL_Status CACHE_InvalidateICache(void)
{
    SCB_InvalidateICache();
    return SPL_OK;
}

SPL_Status CACHE_InvalidateICacheByAddr(volatile void *addr, uint32_t size)
{
    SPL_REQUIRE(size != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(size <= CACHE_BY_ADDR_MAX_SIZE, SPL_ERR_PARAM);
    SPL_REQUIRE(CACHE_Overflows((uint32_t)(uintptr_t)addr, size) == 0U, SPL_ERR_PARAM);
    SCB_InvalidateICache_by_Addr(addr, (int32_t)size);
    return SPL_OK;
}

SPL_Status CACHE_EnableDCache(void)
{
    SPL_REQUIRE((SCB->CCR & SCB_CCR_DC_Msk) == 0U, SPL_ERR_STATE);
    if ((SCB->CACR & (SCB_CACR_FORCEWT_Msk | SCB_CACR_SIWT_Msk)) != 0U)
    {
        /* ERRATA ES0392 2.1.1: FORCEWT/SIWT make cacheable memory write-through; not cleared here
         */
        return SPL_ERR_STATE;
    }
    SCB_EnableDCache();
    return SPL_OK;
}

#if defined(__ARM_ARCH)
#if !defined(__GNUC__)
#error "CACHE_DisableDCache needs GNU inline assembly (Arm Compiler 6, clang or GCC)"
#endif
/* DRIVER-FIX (contract CACHE-6 window rule, open item C-2): the CMSIS 5.6 SCB_DisableDCache keeps
 * its loop variables on the stack (spilled even at -O2, CACHE-T14), and a stack store between
 * CCR.DC = 0 and the final DSB goes straight to memory; the dirty line of the same address is
 * cleaned over it later. Same register sequence as cachel1_armv7.h lines 181-212, but the whole
 * window is one asm statement that uses registers only:
 *   CSSELR = 0; DSB; CCR &= ~DC; DSB; for each set/way: DCCISW = set << 5U | way << 30U; DSB; ISB
 * Force-inlined so the barrier checks see it inside CACHE_DisableDCache. */
__STATIC_FORCEINLINE void CACHE_DisableDCacheSequence(void)
{
    __asm volatile(
        "movs  r0, #0\n\t"
        "str   r0, [%[csselr]]\n\t"
        "dsb   sy\n\t"
        "ldr   r0, [%[ccr]]\n\t"
        "bic   r0, r0, %[dc]\n\t"
        "str   r0, [%[ccr]]\n\t"
        "dsb   sy\n\t"
        "ldr   r1, [%[ccsidr]]\n\t"
        "ubfx  r2, r1, #13, #15\n\t" /* sets - 1 */
        "1:\n\t"
        "ubfx  r3, r1, #3, #10\n\t" /* ways - 1 */
        "2:\n\t"
        "lsl   r0, r2, #5\n\t"
        "and   r0, r0, %[setmsk]\n\t"
        "orr   r0, r0, r3, lsl #30\n\t"
        "str   r0, [%[dccisw]]\n\t"
        "subs  r3, r3, #1\n\t"
        "bcs   2b\n\t"
        "subs  r2, r2, #1\n\t"
        "bcs   1b\n\t"
        "dsb   sy\n\t"
        "isb   sy\n\t"
        :
        : [csselr] "r"(&SCB->CSSELR), [ccr] "r"(&SCB->CCR), [ccsidr] "r"(&SCB->CCSIDR),
          [dccisw] "r"(&SCB->DCCISW), [dc] "r"(SCB_CCR_DC_Msk), [setmsk] "r"(SCB_DCCISW_SET_Msk)
        : "r0", "r1", "r2", "r3", "cc", "memory");
}
#else
/* Host register model: the CMSIS sequence (shim copy); the target asm is checked by CACHE-T14. */
static void CACHE_DisableDCacheSequence(void)
{
    SCB_DisableDCache();
}
#endif

SPL_Status CACHE_DisableDCache(void)
{
    if ((SCB->CCR & SCB_CCR_DC_Msk) == 0U)
    {
        return SPL_OK; /* checked first: nothing to do, no window */
    }
    SPL_REQUIRE(__get_PRIMASK() != 0U,
                SPL_ERR_STATE);    /* an ISR store inside the window would be overwritten */
    CACHE_DisableDCacheSequence(); /* CCR.DC = 0 first, then clean+invalidate all */
    return SPL_OK;
}

SPL_Status CACHE_CleanDCache(void)
{
    SCB_CleanDCache();
    return SPL_OK;
}

SPL_Status CACHE_InvalidateDCache(void)
{
    SPL_REQUIRE((SCB->CCR & SCB_CCR_DC_Msk) == 0U,
                SPL_ERR_STATE); /* would discard the stack and every dirty line */
    SCB_InvalidateDCache();
    return SPL_OK;
}

SPL_Status CACHE_CleanInvalidateDCache(void)
{
    SCB_CleanInvalidateDCache();
    return SPL_OK;
}

SPL_Status CACHE_CleanDCacheByAddr(volatile void *addr, uint32_t size)
{
    SPL_Status st = CACHE_CheckDRange(addr, size);

    if (st != SPL_OK)
    {
        return st;
    }
    SCB_CleanDCache_by_Addr(addr, (int32_t)size);
    return SPL_OK;
}

SPL_Status CACHE_InvalidateDCacheByAddr(volatile void *addr, uint32_t size)
{
    SPL_Status st = CACHE_CheckDRange(addr, size);

    if (st != SPL_OK)
    {
        return st;
    }
    SCB_InvalidateDCache_by_Addr(addr, (int32_t)size);
    return SPL_OK;
}

SPL_Status CACHE_CleanInvalidateDCacheByAddr(volatile void *addr, uint32_t size)
{
    SPL_Status st = CACHE_CheckDRange(addr, size);

    if (st != SPL_OK)
    {
        return st;
    }
    SCB_CleanInvalidateDCache_by_Addr(addr, (int32_t)size);
    return SPL_OK;
}

SPL_Status CACHE_GetEnabled(uint32_t *icache_on, uint32_t *dcache_on)
{
    uint32_t ccr;

    SPL_REQUIRE(icache_on != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(dcache_on != NULL, SPL_ERR_PARAM);
    ccr = SCB->CCR;
    *icache_on = ((ccr & SCB_CCR_IC_Msk) != 0U) ? 1U : 0U;
    *dcache_on = ((ccr & SCB_CCR_DC_Msk) != 0U) ? 1U : 0U;
    return SPL_OK;
}
