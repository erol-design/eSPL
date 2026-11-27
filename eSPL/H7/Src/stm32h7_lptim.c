/* LPTIM1..LPTIM5 driver, v0.5A (Docs/v0.5_TIM_LPTIM_CONTRACT.md). No static state, no waits.
 * Classes (METHOD 1.12): argument and bus clock checks are SPL_REQUIRE (V, FULL only); hardware-set
 * conditions (stale flags, pending confirmations, COUNTRST, the counter reads) are plain returns
 * (R). Written fields are masked at every level (M). The ES0392 2.17.2 rule is kept by
 * construction: the driver clears a flag whose interrupt enable is off only while IER == 0 (polling
 * mode) and never with an interrupt enabled for another flag. */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_lptim.h"
#include "stm32h7_rcc.h"

#define LPF_UPDOWN 0x01U /* UP / DOWN flags and enables (LPTIM1, LPTIM2) */
#define LPF_ENC 0x02U    /* encoder mode */
#define LPF_IN1 0x04U    /* Input1 is connected */
#define LPF_APB4 0x08U   /* LPTIM2..5 are on APB4 */

typedef struct
{
    uint32_t base;
    uint32_t enable_mask;
    uint32_t features;
    uint32_t flag_mask;
    uint32_t trig_valid; /* TRIGSEL codes that are connected, bit n = code n */
    uint32_t in1_max;
    uint32_t in2_max; /* 0 = IN2SEL absent (must be 0) */
} Lp_Desc;

static const Lp_Desc lp_table[] = {
    {LPTIM1_BASE, RCC_APB1LENR_LPTIM1EN, LPF_UPDOWN | LPF_ENC | LPF_IN1, 0x7FU, 0xFFU, 1U, 1U},
    {LPTIM2_BASE, RCC_APB4ENR_LPTIM2EN, LPF_UPDOWN | LPF_ENC | LPF_IN1 | LPF_APB4, 0x7FU, 0xFFU, 3U,
     1U},
    {LPTIM3_BASE, RCC_APB4ENR_LPTIM3EN, LPF_IN1 | LPF_APB4, 0x1FU, 0xC2U, 3U, 0U},
    {LPTIM4_BASE, RCC_APB4ENR_LPTIM4EN, LPF_APB4, 0x1FU, 0xC4U, 0U, 0U},
    {LPTIM5_BASE, RCC_APB4ENR_LPTIM5EN, LPF_APB4, 0x1FU, 0xE0U, 0U, 0U},
};

#define LP_COUNT ((uint32_t)(sizeof(lp_table) / sizeof(lp_table[0])))

/* Pure helpers (Tools/pure_checks.txt): table lookups, arithmetic or plain register reads of CR /
 * CFGR / IER / ISR / ARR / CMP and RCC ENR. Never CNT, never ICR. */

static const Lp_Desc *Lp_Find(const LPTIM_TypeDef *l)
{
    uint32_t i;

    for (i = 0U; i < LP_COUNT; i++)
    {
        if ((uintptr_t)l == (uintptr_t)lp_table[i].base)
        {
            return &lp_table[i];
        }
    }
    return NULL;
}

static uint32_t Lp_ClockOn(const Lp_Desc *d)
{
    uint32_t enr = ((d->features & LPF_APB4) != 0U) ? RCC->APB4ENR : RCC->APB1LENR;

    return ((enr & d->enable_mask) != 0U) ? 1U : 0U;
}

static uint32_t Lp_Enabled(const LPTIM_TypeDef *l)
{
    return ((l->CR & LPTIM_CR_ENABLE) != 0U) ? 1U : 0U;
}

/* Input1 is needed by the external clock, the external count and the encoder. */
static uint32_t Lp_UsesInput1(const LPTIM_InitTypeDef *c)
{
    return ((c->clock_source != 0U) || (c->count_external != 0U) || (c->encoder != 0U)) ? 1U : 0U;
}

/* Init checks that need the instance table, grouped so the REQUIRE conditions stay readable. */
static uint32_t Lp_InitRangesOk(const LPTIM_InitTypeDef *c)
{
    uint32_t ok = 1U;

    if ((c->clock_source > 1U) || (c->clock_polarity > 2U) || (c->clock_filter > 3U) ||
        (c->trigger_filter > 3U) || (c->prescaler > 7U) || (c->trigger_source > 7U) ||
        (c->trigger_edge > 3U) || (c->timeout > 1U) || (c->set_once > 1U) ||
        (c->output_inverted > 1U) || (c->preload > 1U) || (c->count_external > 1U) ||
        (c->encoder > 1U) || (c->in1_select > 3U) || (c->in2_select > 3U))
    {
        ok = 0U;
    }
    return ok;
}

static uint32_t Lp_InitRulesOk(const Lp_Desc *d, const LPTIM_InitTypeDef *c)
{
    uint32_t ok = 1U;

    if ((c->trigger_edge != 0U) && (((d->trig_valid >> c->trigger_source) & 1U) == 0U))
    {
        ok = 0U; /* a trigger input that is not connected never arrives */
    }
    if ((c->clock_source == 1U) && (c->clock_polarity == 2U))
    {
        ok = 0U; /* the external clock takes one edge (RM 43.4.12) */
    }
    if (c->encoder != 0U)
    {
        if (((d->features & LPF_ENC) == 0U) || (c->clock_source != 1U) || (c->prescaler != 0U) ||
            (c->count_external != 0U) || (c->in2_select > d->in2_max))
        {
            ok = 0U;
        }
    }
    if ((c->timeout != 0U) && (c->trigger_edge == 0U))
    {
        ok = 0U; /* TIMOUT means something only with a trigger */
    }
    if ((c->count_external != 0U) && (c->clock_source == 0U) && (c->prescaler != 0U))
    {
        ok = 0U; /* the internal clock must not be prescaled for an external count */
    }
    if ((Lp_UsesInput1(c) != 0U) &&
        (((d->features & LPF_IN1) == 0U) || ((d->in1_max == 3U) && (d->in2_max == 0U) &&
                                             ((c->in1_select == 0U) || (c->in1_select == 3U)))))
    {
        ok = 0U; /* no Input1 (LPTIM4 / 5) or an unconnected mux (LPTIM3 IN1SEL 0 / 3) */
    }
    if ((c->in1_select > d->in1_max) || (c->in2_select > d->in2_max))
    {
        ok = 0U;
    }
    return ok;
}

SPL_Status LPTIM_Init(LPTIM_TypeDef *lptim, const LPTIM_InitTypeDef *cfg)
{
    const Lp_Desc *d = Lp_Find(lptim);
    uint32_t cfgr;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Lp_InitRangesOk(cfg) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Lp_InitRulesOk(d, cfg) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Lp_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Lp_Enabled(lptim) == 0U, SPL_ERR_STATE);
    /* M: every field masked, reserved bits 0. */
    cfgr = (cfg->clock_source & 1U) << LPTIM_CFGR_CKSEL_Pos;
    cfgr |= (cfg->clock_polarity & 3U) << LPTIM_CFGR_CKPOL_Pos;
    cfgr |= (cfg->clock_filter & 3U) << LPTIM_CFGR_CKFLT_Pos;
    cfgr |= (cfg->trigger_filter & 3U) << LPTIM_CFGR_TRGFLT_Pos;
    cfgr |= (cfg->prescaler & 7U) << LPTIM_CFGR_PRESC_Pos;
    cfgr |= (cfg->trigger_source & 7U) << LPTIM_CFGR_TRIGSEL_Pos;
    cfgr |= (cfg->trigger_edge & 3U) << LPTIM_CFGR_TRIGEN_Pos;
    cfgr |= (cfg->timeout & 1U) << LPTIM_CFGR_TIMOUT_Pos;
    cfgr |= (cfg->set_once & 1U) << LPTIM_CFGR_WAVE_Pos;
    cfgr |= (cfg->output_inverted & 1U) << LPTIM_CFGR_WAVPOL_Pos;
    cfgr |= (cfg->preload & 1U) << LPTIM_CFGR_PRELOAD_Pos;
    cfgr |= (cfg->count_external & 1U) << LPTIM_CFGR_COUNTMODE_Pos;
    cfgr |= (cfg->encoder & 1U) << LPTIM_CFGR_ENC_Pos;
    if (d->in2_max != 0U)
    {
        lptim->CFGR2 = ((cfg->in1_select & 3U) << LPTIM_CFGR2_IN1SEL_Pos) |
                       ((cfg->in2_select & 1U) << LPTIM_CFGR2_IN2SEL_Pos);
    }
    else if (d->in1_max != 0U)
    {
        lptim->CFGR2 = (cfg->in1_select & 3U) << LPTIM_CFGR2_IN1SEL_Pos; /* LPTIM3 */
    }
    else
    {
        /* LPTIM4 / 5: CFGR2 is not written */
    }
    lptim->CFGR = cfgr;
    return SPL_OK;
}

SPL_Status LPTIM_InterruptConfig(LPTIM_TypeDef *lptim, uint32_t mask)
{
    const Lp_Desc *d = Lp_Find(lptim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((mask & ~d->flag_mask) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Lp_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Lp_Enabled(lptim) == 0U, SPL_ERR_STATE);
    /* R: an enable that turns on while its flag is set raises no interrupt (RM 43.6). */
    if ((lptim->ISR & mask) != 0U)
    {
        return SPL_ERR_STATE;
    }
    lptim->IER = mask & d->flag_mask;
    return SPL_OK;
}

SPL_Status LPTIM_Enable(LPTIM_TypeDef *lptim)
{
    const Lp_Desc *d = Lp_Find(lptim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Lp_ClockOn(d) != 0U, SPL_ERR_STATE);
    lptim->CR = LPTIM_CR_ENABLE; /* RSTARE is write-only: 0 is written, no command bits */
    return SPL_OK;
}

SPL_Status LPTIM_Disable(LPTIM_TypeDef *lptim)
{
    const Lp_Desc *d = Lp_Find(lptim);
    RCC_PeriphId id;
    SPL_Status st;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Lp_ClockOn(d) != 0U, SPL_ERR_STATE);
    /* ES0392 2.17.1: ENABLE is never cleared by software; the whole peripheral is reset instead. */
    if (lptim == LPTIM1)
    {
        id = RCC_PERIPH_LPTIM1;
    }
    else if (lptim == LPTIM2)
    {
        id = RCC_PERIPH_LPTIM2;
    }
    else if (lptim == LPTIM3)
    {
        id = RCC_PERIPH_LPTIM3;
    }
    else if (lptim == LPTIM4)
    {
        id = RCC_PERIPH_LPTIM4;
    }
    else
    {
        id = RCC_PERIPH_LPTIM5;
    }
    st = RCC_AssertPeriphReset(id);
    if (st != SPL_OK)
    {
        return st;
    }
    return RCC_ReleasePeriphReset(id); /* a failure here leaves the LPTIM in reset: visible */
}

SPL_Status LPTIM_Start(LPTIM_TypeDef *lptim, uint32_t mode)
{
    const Lp_Desc *d = Lp_Find(lptim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(mode <= LPTIM_START_SINGLE, SPL_ERR_PARAM);
    SPL_REQUIRE(Lp_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Lp_Enabled(lptim) != 0U, SPL_ERR_STATE); /* the hardware discards the command */
    SPL_REQUIRE(!((mode == LPTIM_START_SINGLE) && ((lptim->CFGR & LPTIM_CFGR_ENC) != 0U)),
                SPL_ERR_STATE);
    lptim->CR =
        LPTIM_CR_ENABLE | ((mode == LPTIM_START_SINGLE) ? LPTIM_CR_SNGSTRT : LPTIM_CR_CNTSTRT);
    return SPL_OK;
}

/* Common ARR / CMP write: `is_arr` selects the register, its OK flag / enable bit and pending
 * field. */
static SPL_Status Lp_WriteValue(LPTIM_TypeDef *lptim, LPTIM_SyncTypeDef *sync, uint32_t value,
                                uint32_t is_arr)
{
    uint32_t okbit = (is_arr != 0U) ? LPTIM_ISR_ARROK : LPTIM_ISR_CMPOK;
    uint32_t okcf = (is_arr != 0U) ? LPTIM_ICR_ARROKCF : LPTIM_ICR_CMPOKCF;
    uint32_t ier = lptim->IER;
    uint32_t isr = lptim->ISR;
    uint32_t pending = (is_arr != 0U) ? sync->arr_pending : sync->cmp_pending;

    /* R: a confirmation that was never taken (interrupt mode), or a write still unconfirmed. */
    if ((ier != 0U) && ((isr & okbit) != 0U) && (pending == 0U))
    {
        return SPL_ERR_STATE;
    }
    if (ier != 0U)
    {
        if (pending != 0U)
        {
            return SPL_BUSY; /* the flag stays set until the ISR runs: the ISR confirms */
        }
    }
    else if ((pending != 0U) && ((isr & okbit) == 0U))
    {
        return SPL_BUSY;
    }
    else
    {
        /* polling mode: the previous write is confirmed or nothing is pending */
    }
    if (ier == 0U)
    {
        lptim->ICR = okcf; /* no enable is on: ES0392 2.17.2 allows the clear */
    }
    /* CCL-2: pending is set BEFORE the register write. The OK flag arrives some kernel clocks after
     * the write; if this thread is held off right after the write (a longer interrupt) the LPTIM
     * ISR would clear the flag and "pending = 0" first, and a later "pending = 1" would stay set
     * forever (every next write BUSY). The barrier keeps the plain store ahead of the write. */
    if (is_arr != 0U)
    {
        sync->arr_pending = 1U;
        __DMB();
        lptim->ARR = value & 0xFFFFU;
    }
    else
    {
        sync->cmp_pending = 1U;
        __DMB();
        lptim->CMP = value & 0xFFFFU;
    }
    return SPL_OK;
}

SPL_Status LPTIM_SetAutoReload(LPTIM_TypeDef *lptim, LPTIM_SyncTypeDef *sync, uint32_t arr)
{
    const Lp_Desc *d = Lp_Find(lptim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(sync != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((arr >= 1U) && (arr <= 0xFFFFU), SPL_ERR_PARAM);
    SPL_REQUIRE(arr > lptim->CMP, SPL_ERR_PARAM); /* ARR must be strictly above CMP (RM) */
    SPL_REQUIRE(Lp_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Lp_Enabled(lptim) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((lptim->IER == 0U) || ((lptim->IER & LPTIM_IER_ARROKIE) != 0U), SPL_ERR_STATE);
    SPL_REQUIRE(!((arr < lptim->ARR) && ((lptim->CFGR & LPTIM_CFGR_PRELOAD) == 0U)), SPL_ERR_STATE);
    return Lp_WriteValue(lptim, sync, arr, 1U);
}

SPL_Status LPTIM_SetCompare(LPTIM_TypeDef *lptim, LPTIM_SyncTypeDef *sync, uint32_t cmp)
{
    const Lp_Desc *d = Lp_Find(lptim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(sync != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(cmp <= 0xFFFFU, SPL_ERR_PARAM);
    SPL_REQUIRE(cmp < lptim->ARR, SPL_ERR_PARAM); /* CMP must stay below ARR (RM) */
    SPL_REQUIRE(Lp_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Lp_Enabled(lptim) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((lptim->IER == 0U) || ((lptim->IER & LPTIM_IER_CMPOKIE) != 0U), SPL_ERR_STATE);
    return Lp_WriteValue(lptim, sync, cmp, 0U);
}

SPL_Status LPTIM_PollWrite(LPTIM_TypeDef *lptim, LPTIM_SyncTypeDef *sync)
{
    const Lp_Desc *d = Lp_Find(lptim);
    uint32_t isr;
    uint32_t ier;
    uint32_t flags;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(sync != NULL, SPL_ERR_PARAM);
    isr = lptim->ISR;
    ier = lptim->IER;
    if (ier != 0U)
    {
        /* interrupt mode, from the LPTIM ISR: every set OK flag with its enable is cleared first,
         * the pending field only after the clear (a thread must not see "free" with the flag still
         * set) */
        flags = isr & ier & (LPTIM_ISR_ARROK | LPTIM_ISR_CMPOK);
        if (flags != 0U)
        {
            lptim->ICR = flags;
            (void)lptim->ISR;
            if ((flags & LPTIM_ISR_ARROK) != 0U)
            {
                sync->arr_pending = 0U;
            }
            if ((flags & LPTIM_ISR_CMPOK) != 0U)
            {
                sync->cmp_pending = 0U;
            }
        }
    }
    else
    {
        if ((sync->arr_pending != 0U) && ((isr & LPTIM_ISR_ARROK) != 0U))
        {
            sync->arr_pending = 0U;
        }
        if ((sync->cmp_pending != 0U) && ((isr & LPTIM_ISR_CMPOK) != 0U))
        {
            sync->cmp_pending = 0U;
        }
    }
    return ((sync->arr_pending == 0U) && (sync->cmp_pending == 0U)) ? SPL_OK : SPL_BUSY;
}

SPL_Status LPTIM_ReadCounter(LPTIM_TypeDef *lptim, uint32_t *count)
{
    const Lp_Desc *d = Lp_Find(lptim);
    uint32_t a;
    uint32_t b;
    uint32_t c;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(count != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Lp_ClockOn(d) != 0U, SPL_ERR_STATE);
    a = lptim->CNT;
    b = lptim->CNT;
    if (a == b)
    {
        *count = a & 0xFFFFU;
        return SPL_OK;
    }
    c = lptim->CNT;
    if (b == c)
    {
        *count = b & 0xFFFFU;
        return SPL_OK;
    }
    return SPL_BUSY; /* the asynchronous counter changed on all three reads: try again */
}

SPL_Status LPTIM_GenerateCounterReset(LPTIM_TypeDef *lptim)
{
    const Lp_Desc *d = Lp_Find(lptim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Lp_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Lp_Enabled(lptim) != 0U, SPL_ERR_STATE);
    /* R: COUNTRST must never be set while it is still 1 (RM 43.7.5). */
    if ((lptim->CR & LPTIM_CR_COUNTRST) != 0U)
    {
        return SPL_BUSY;
    }
    lptim->CR = LPTIM_CR_ENABLE | LPTIM_CR_COUNTRST;
    return SPL_OK;
}

SPL_Status LPTIM_GetFlags(LPTIM_TypeDef *lptim, uint32_t *flags)
{
    const Lp_Desc *d = Lp_Find(lptim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Lp_ClockOn(d) != 0U, SPL_ERR_STATE);
    *flags = lptim->ISR & d->flag_mask;
    return SPL_OK;
}

SPL_Status LPTIM_ClearFlags(LPTIM_TypeDef *lptim, uint32_t flags)
{
    const Lp_Desc *d = Lp_Find(lptim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((flags != 0U) && ((flags & ~d->flag_mask) == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(Lp_ClockOn(d) != 0U, SPL_ERR_STATE);
    /* ES0392 2.17.2: with any interrupt enabled, only a flag whose own enable is set may be
     * cleared. */
    SPL_REQUIRE((lptim->IER == 0U) || ((flags & ~lptim->IER) == 0U), SPL_ERR_STATE);
    lptim->ICR = flags & d->flag_mask;
    (void)lptim->ISR; /* METHOD 1.7: the clear has reached the peripheral before return */
    return SPL_OK;
}
