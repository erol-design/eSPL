/* RAM ECC monitoring unit RAMECC driver (Docs/v0.4B_RNG_RAMECC_CONTRACT.md, RM0433 Rev 9 section
 * 3). New code (no port source): a functional safety diagnostic. No static state, no waits, no
 * write outside CR and IER. SR is cleared by a read, then a store of the read value with the
 * selected flags cleared: the RM says rc_w0 but the silicon is plain read / write (HW-075,
 * NUCLEO-H753ZI 2026-11-18), so unselected flags must be written back as read, never as ones.
 * Classes (METHOD 1.11): the argument checks are SPL_REQUIRE (V, FULL only);
 * the D2 clock ready check (BUSY, provisional UD-7) and the double error result of GetStatus
 * (provisional UD-6) are plain returns at every level. All checks and reads of one API come before
 * its first write. */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_ramecc.h"
#include "stm32h7_ramecc_map.h"

#define RAMECC_IRQ_SHIFT RAMECC_CR_ECCSEIE_Pos /* RAMECC_MON_IRQ_* -> MxCR bits 2..4 */
#define RAMECC_CR_IRQ_MASK (RAMECC_CR_ECCSEIE | RAMECC_CR_ECCDEIE | RAMECC_CR_ECCDEBWIE)
#define RAMECC_DOUBLE_FLAGS (RAMECC_FLAG_DOUBLE | RAMECC_FLAG_DOUBLE_BW)

/* Pure helpers (Tools/pure_checks.txt): arithmetic or plain register reads, no side effect. */

/* Monitor index in range (RAMECC_Monitor value n < 12). */
static uint32_t Ramecc_Valid(uint32_t mon)
{
    return (mon < RAMECC_MONITOR_COUNT) ? 1U : 0U;
}

/* RCC_CR.D2CKRDY: the D2 domain clocks run (RM0433 8.7.2); RAMECC2 sits in D2. */
static uint32_t Ramecc_D2Ready(void)
{
    return ((RCC->CR & RCC_CR_D2CKRDY) != 0U) ? 1U : 0U;
}

/* 1 when monitor mon (valid) is in D2 and the D2 clock is not ready (result, not validation). */
static uint32_t Ramecc_D2Busy(uint32_t mon)
{
    return ((ramecc_domain[mon] == (uint32_t)RAMECC_UNIT_D2) && (Ramecc_D2Ready() == 0U)) ? 1U : 0U;
}

SPL_Status RAMECC_UnitInterruptConfig(RAMECC_Unit unit, uint32_t mask)
{
    uint32_t u = (uint32_t)unit;

    SPL_REQUIRE(u < RAMECC_UNIT_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE((mask & ~RAMECC_UNIT_IRQ_ALL) == 0U, SPL_ERR_PARAM);
    if ((u == (uint32_t)RAMECC_UNIT_D2) && (Ramecc_D2Ready() == 0U))
    {
        return SPL_BUSY; /* R: D2 clock not ready (provisional UD-7) */
    }
    /* IER has no bit outside the four enables: one plain store, no read-back needed */
    ramecc_unit[u]->IER = mask;
    return SPL_OK;
}

SPL_Status RAMECC_MonitorInit(RAMECC_Monitor mon, const RAMECC_MonitorInitTypeDef *init)
{
    uint32_t m = (uint32_t)mon;

    SPL_REQUIRE(Ramecc_Valid(m) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(init != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((init->irq_mask & ~RAMECC_MON_IRQ_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(init->latch <= 1U, SPL_ERR_PARAM);
    if (Ramecc_D2Busy(m) != 0U)
    {
        return SPL_BUSY; /* R: D2 clock not ready (provisional UD-7) */
    }
    /* All fields in one store; ECCSEIE stays off unless asked for (single error storm risk) */
    ramecc_mon[m]->CR =
        (init->irq_mask << RAMECC_IRQ_SHIFT) | ((init->latch != 0U) ? RAMECC_CR_ECCELEN : 0U);
    return SPL_OK;
}

SPL_Status RAMECC_MonitorDeInit(RAMECC_Monitor mon)
{
    uint32_t m = (uint32_t)mon;

    SPL_REQUIRE(Ramecc_Valid(m) != 0U, SPL_ERR_PARAM);
    if (Ramecc_D2Busy(m) != 0U)
    {
        return SPL_BUSY;
    }
    /* Flags are not cleared (diagnostics are never dropped silently); FAR / FDR / FECR untouched */
    ramecc_mon[m]->CR = 0U;
    return SPL_OK;
}

SPL_Status RAMECC_MonitorGetStatus(RAMECC_Monitor mon, RAMECC_MonitorStatus *st)
{
    uint32_t m = (uint32_t)mon;
    uint32_t sr;
    uint32_t cr;

    SPL_REQUIRE(Ramecc_Valid(m) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(st != NULL, SPL_ERR_PARAM);
    if (Ramecc_D2Busy(m) != 0U)
    {
        return SPL_BUSY; /* output unchanged */
    }
    sr = ramecc_mon[m]->SR; /* one snapshot of SR, one of CR */
    cr = ramecc_mon[m]->CR;
    st->flags = sr & RAMECC_FLAG_ALL;
    st->irq_mask = (cr & RAMECC_CR_IRQ_MASK) >> RAMECC_IRQ_SHIFT;
    st->latch_enabled = ((cr & RAMECC_CR_ECCELEN) != 0U) ? 1U : 0U;
    st->reserved[0] = 0U;
    st->reserved[1] = 0U;
    st->reserved[2] = 0U;
    if ((st->flags & RAMECC_DOUBLE_FLAGS) != 0U)
    {
        return SPL_ERR_HW; /* R (provisional UD-6): data integrity lost; *st is filled anyway */
    }
    return SPL_OK;
}

SPL_Status RAMECC_MonitorGetErrorRecord(RAMECC_Monitor mon, RAMECC_ErrorRecord *rec)
{
    uint32_t m = (uint32_t)mon;
    const RAMECC_MonitorTypeDef *mp;
    uint32_t before;
    uint32_t cr;
    uint32_t addr;
    uint32_t datal;
    uint32_t datah = 0U;
    uint32_t fec;
    uint8_t wide;

    SPL_REQUIRE(Ramecc_Valid(m) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(rec != NULL, SPL_ERR_PARAM);
    if (Ramecc_D2Busy(m) != 0U)
    {
        return SPL_BUSY; /* record unchanged */
    }
    mp = ramecc_mon[m];
    wide = (((RAMECC_WIDE_MASK >> m) & 1UL) != 0UL) ? 1U : 0U;
    /* Fixed order: SR, CR, FAR, FDRL, [FDRH], FECR, SR. MxFDRH is reserved on 32 bit monitors. */
    before = mp->SR;
    cr = mp->CR;
    addr = mp->FAR;
    datal = mp->FDRL;
    if (wide != 0U)
    {
        datah = mp->FDRH;
    }
    fec = mp->FECR;
    rec->flags_after = mp->SR & RAMECC_FLAG_ALL;
    rec->flags_before = before & RAMECC_FLAG_ALL;
    rec->latch_enabled = ((cr & RAMECC_CR_ECCELEN) != 0U) ? 1U : 0U;
    rec->fadd = addr;
    rec->fdatal = datal;
    rec->fdatah = datah;
    rec->has_fdatah = wide;
    rec->fec = fec;
    rec->reserved[0] = 0U;
    rec->reserved[1] = 0U;
    return SPL_OK;
}

SPL_Status RAMECC_MonitorClearFlags(RAMECC_Monitor mon, uint32_t flags)
{
    uint32_t m = (uint32_t)mon;
    uint32_t sr;

    SPL_REQUIRE(Ramecc_Valid(m) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((flags & ~RAMECC_FLAG_ALL) == 0U, SPL_ERR_PARAM);
    if (Ramecc_D2Busy(m) != 0U)
    {
        return SPL_BUSY;
    }
    /* RAMECC_MxSR is plain read / write on the silicon (NUCLEO-H753ZI: a store of 7 reads back 7,
     * a store of 0 reads back 0), NOT rc_w0 as RM0433 3.4.3 says (HW-075). Writing 1 would SET a
     * flag, so the store carries the read value with the selected flags cleared and the other
     * flags are kept as read. A flag that hardware sets between the read and the store is lost
     * (HW-075). Reserved bits are written 0. */
    sr = ramecc_mon[m]->SR;
    ramecc_mon[m]->SR = sr & ~flags & RAMECC_FLAG_ALL;
    (void)ramecc_mon[m]->SR; /* METHOD 1.7: the clear has reached the peripheral before return */
    return SPL_OK;
}

SPL_Status RAMECC_GetErrorMonitors(uint32_t *mask, uint32_t *skipped)
{
    uint32_t m;
    uint32_t found = 0U;
    uint32_t skip = 0U;
    uint32_t d2ready;

    SPL_REQUIRE(mask != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(skipped != NULL, SPL_ERR_PARAM);
    d2ready = Ramecc_D2Ready(); /* one RCC_CR read; D1 and D3 do not depend on it */
    for (m = 0U; m < RAMECC_MONITOR_COUNT; m++)
    {
        if ((ramecc_domain[m] == (uint32_t)RAMECC_UNIT_D2) && (d2ready == 0U))
        {
            skip |= (1UL << m); /* not scanned: bit in *skipped, NOT clean */
        }
        else if ((ramecc_mon[m]->SR & RAMECC_FLAG_ALL) != 0U)
        {
            found |= (1UL << m);
        }
        else
        {
            /* scanned, no flag */
        }
    }
    *mask = found;
    *skipped = skip;
    return (skip == 0U) ? SPL_OK : SPL_BUSY; /* R: D2 not scanned; outputs filled either way */
}
