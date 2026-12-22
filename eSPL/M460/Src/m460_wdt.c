/* WDT / WWDT driver, see Inc/m460_wdt.h and Docs/v0.1_WDT_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_wdt.h"
#include "m460_priv.h"

#define WDT_FEED_KEY 0x00005AA5U
#define WDT_CONFIG_MASK                                                                            \
    (WDT_CTL_TOUTSEL_Msk | WDT_CTL_WDTEN_Msk | WDT_CTL_INTEN_Msk | WDT_CTL_WKEN_Msk |              \
     WDT_CTL_RSTEN_Msk)
/* Bits that a read-modify-write keeps: configuration and ICEDEBUG, never the flags. */
#define WDT_CTL_KEEP (WDT_CONFIG_MASK | WDT_CTL_ICEDEBUG_Msk)
#define WWDT_WINDOW_MAX 62U

static uint32_t WDT_ClockOn(void)
{
    return ((CLK->APBCLK0 & CLK_APBCLK0_WDTCKEN_Msk) != 0U) ? 1U : 0U;
}

/* Smallest window value for a prescaler code (TRM table 6.15-2). */
static uint32_t WWDT_WindowMin(uint32_t code)
{
    return (code == 0U) ? 3U : ((code == 1U) ? 2U : 1U);
}

SPL_Status WDT_StructInit(WDT_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->interval = WDT_INTERVAL_16384;
    cfg->resetDelay = WDT_DELAY_1026;
    cfg->resetChip = 1U;
    cfg->interrupt = 0U;
    cfg->wakeup = 0U;
    return SPL_OK;
}

SPL_Status WDT_Init(const WDT_InitTypeDef *cfg)
{
    uint32_t ctl;
    uint32_t old;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(WDT_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    if ((cfg->interval > WDT_INTERVAL_1048576) || (cfg->resetDelay > WDT_DELAY_3) ||
        (cfg->resetChip > 1U) || (cfg->interrupt > 1U) || (cfg->wakeup > cfg->interrupt))
    {
        /* field spill, a cleared flag, a wake-up without its interrupt (or wakeup above 1) */
        return SPL_ERR_PARAM;
    }
    old = WDT->CTL;
    if ((old & WDT_CTL_SYNC_Msk) != 0U)
    {
        return SPL_BUSY; /* earlier enable / disable not active yet */
    }
    ctl = (cfg->interval << WDT_CTL_TOUTSEL_Pos) | WDT_CTL_WDTEN_Msk |
          ((uint32_t)cfg->interrupt << WDT_CTL_INTEN_Pos) |
          ((uint32_t)cfg->wakeup << WDT_CTL_WKEN_Pos) |
          ((uint32_t)cfg->resetChip << WDT_CTL_RSTEN_Pos);
    WDT->RSTCNT = WDT_FEED_KEY; /* a WDT that already runs gets the full new interval */
    WDT->ALTCTL = cfg->resetDelay;
    WDT->CTL = (old & WDT_CTL_ICEDEBUG_Msk) | ctl;
    if (((WDT->CTL & WDT_CONFIG_MASK) != ctl) || (WDT->ALTCTL != cfg->resetDelay))
    {
        return SPL_ERR_HW; /* no protection by this watchdog */
    }
    return SPL_OK;
}

SPL_Status WDT_DeInit(void)
{
    uint32_t old;

    SPL_REQUIRE(WDT_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(M460_RegistersUnlocked() != 0U, SPL_ERR_STATE);
    old = WDT->CTL;
    if ((old & WDT_CTL_SYNC_Msk) != 0U)
    {
        return SPL_BUSY; /* earlier enable / disable not active yet */
    }
    WDT->CTL = old & (WDT_CTL_ICEDEBUG_Msk | WDT_CTL_TOUTSEL_Msk);
    if ((WDT->CTL & WDT_CTL_WDTEN_Msk) != 0U)
    {
        return SPL_ERR_HW; /* still running: forced by CONFIG0, or write refused */
    }
    return SPL_OK;
}

SPL_Status WDT_IsActive(uint8_t *active)
{
    SPL_REQUIRE(active != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(WDT_ClockOn() != 0U, SPL_ERR_STATE);
    *active = ((WDT->CTL & (WDT_CTL_WDTEN_Msk | WDT_CTL_SYNC_Msk)) == WDT_CTL_WDTEN_Msk) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status WDT_Feed(void)
{
    SPL_REQUIRE(WDT_ClockOn() != 0U, SPL_ERR_STATE);
    WDT->RSTCNT = WDT_FEED_KEY;
    return SPL_OK;
}

SPL_Status WDT_ReadFlags(uint32_t *flags)
{
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(WDT_ClockOn() != 0U, SPL_ERR_STATE);
    *flags = WDT->CTL & WDT_FLAGS_ALL;
    return SPL_OK;
}

SPL_Status WDT_ClearFlags(uint32_t flags)
{
    if (flags == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen */
    }
    SPL_REQUIRE(WDT_ClockOn() != 0U, SPL_ERR_STATE);
    if ((flags & ~WDT_FLAGS_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* configuration bit */
    }
    WDT->CTL = (WDT->CTL & WDT_CTL_KEEP) | flags; /* only the given flags are written as 1 */
    /* RSTF and WKF cannot be set again while the core runs: one still set was not cleared (WKF
     * is write-protected in the vendor header, not in the TRM p. 965). IF can come again. */
    if ((WDT->CTL & flags & (WDT_FLAG_RESET | WDT_FLAG_WAKEUP)) != 0U)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status WWDT_StructInit(WWDT_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->prescalerCode = 5U;
    cfg->window = 32U;
    cfg->interrupt = 0U;
    return SPL_OK;
}

SPL_Status WWDT_Init(const WWDT_InitTypeDef *cfg)
{
    uint32_t ctl;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(WDT_ClockOn() != 0U, SPL_ERR_STATE);
    if ((cfg->prescalerCode > WWDT_PRESCALER_CODE_MAX) || (cfg->window > WWDT_WINDOW_MAX) ||
        (cfg->window < WWDT_WindowMin(cfg->prescalerCode)) || (cfg->interrupt > 1U))
    {
        return SPL_ERR_PARAM; /* window excluded by the TRM, or a field that would spill */
    }
    if ((WWDT->CTL & WWDT_CTL_WWDTEN_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* write-once register already used */
    }
    ctl = (cfg->window << WWDT_CTL_CMPDAT_Pos) | (cfg->prescalerCode << WWDT_CTL_PSCSEL_Pos) |
          ((uint32_t)cfg->interrupt << WWDT_CTL_INTEN_Pos) | WWDT_CTL_WWDTEN_Msk;
    WWDT->CTL = ctl;
    if (WWDT->CTL != ctl)
    {
        return SPL_ERR_HW; /* configuration not taken */
    }
    return SPL_OK;
}

SPL_Status WWDT_Feed(void)
{
    SPL_REQUIRE(WDT_ClockOn() != 0U, SPL_ERR_STATE);
    if (((WWDT->STATUS & WWDT_FLAG_WINDOW) == 0U) ||
        ((WWDT->CNT & WWDT_CNT_CNTDAT_Msk) >
         ((WWDT->CTL & WWDT_CTL_CMPDAT_Msk) >> WWDT_CTL_CMPDAT_Pos)))
    {
        return SPL_ERR_STATE; /* too early, or this window was fed: the write would reset the chip
                               */
    }
    WWDT->RLDCNT = WDT_FEED_KEY;
    WWDT->STATUS = WWDT_FLAG_WINDOW; /* write-1-to-clear: the window is used up */
    return SPL_OK;
}

SPL_Status WWDT_ReadCounter(uint32_t *count)
{
    SPL_REQUIRE(count != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(WDT_ClockOn() != 0U, SPL_ERR_STATE);
    *count = WWDT->CNT & WWDT_CNT_CNTDAT_Msk;
    return SPL_OK;
}

SPL_Status WWDT_ReadFlags(uint32_t *flags)
{
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(WDT_ClockOn() != 0U, SPL_ERR_STATE);
    *flags = WWDT->STATUS & (WWDT_FLAG_WINDOW | WWDT_FLAG_RESET);
    return SPL_OK;
}

SPL_Status WWDT_ClearResetFlag(void)
{
    SPL_REQUIRE(WDT_ClockOn() != 0U, SPL_ERR_STATE);
    WWDT->STATUS = WWDT_FLAG_RESET; /* write-1-to-clear: direct write of the mask */
    (void)WWDT->STATUS;             /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}
