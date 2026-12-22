/* TIMER driver, see Inc/m460_timer.h and Docs/v0.1_TIMER_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_timer.h"
#include "m460_priv.h"

#define TIMER_TRIGGERS_OFFERED (TIMER_TRIGGER_EADC | TIMER_TRIGGER_PDMA | TIMER_TRIGGER_DAC)
#define TIMER_PPM 1000000U
/* Toggle output mode, not offered by TIMER_Init: marks "not configured". CMP cannot be the mark:
 * the values 0 and 1 must never be written (TRM TIMERx_CMP Note 1). */
#define TIMER_MODE_MARK (2UL << TIMER_CTL_OPMODE_Pos)

/* Clock enable bit of the instance in CLK_APBCLK0; 0: not a timer. */
static uint32_t TIMER_ClockMask(const TIMER_T *timer)
{
    uint32_t mask = 0U;

    if (timer == TIMER0)
    {
        mask = CLK_APBCLK0_TMR0CKEN_Msk;
    }
    else if (timer == TIMER1)
    {
        mask = CLK_APBCLK0_TMR1CKEN_Msk;
    }
    else if (timer == TIMER2)
    {
        mask = CLK_APBCLK0_TMR2CKEN_Msk;
    }
    else if (timer == TIMER3)
    {
        mask = CLK_APBCLK0_TMR3CKEN_Msk;
    }
    else
    {
        /* not a timer */
    }
    return mask;
}

static uint32_t TIMER_ClockOn(const TIMER_T *timer)
{
    return ((CLK->APBCLK0 & TIMER_ClockMask(timer)) != 0U) ? 1U : 0U;
}

static uint32_t TIMER_ModeValid(uint32_t mode)
{
    return ((mode == TIMER_MODE_ONE_SHOT) || (mode == TIMER_MODE_REPEAT) ||
            (mode == TIMER_MODE_FREE_RUN))
               ? 1U
               : 0U;
}

static uint32_t TIMER_CompareValid(uint32_t compare)
{
    return ((compare >= TIMER_COMPARE_MIN) && (compare <= TIMER_COMPARE_MAX)) ? 1U : 0U;
}

/* 1 after a good TIMER_Init: CMP is 0 after a reset, the mode is the mark after a failed TIMER_Init
 * and after TIMER_DeInit. */
static uint32_t TIMER_IsConfigured(const TIMER_T *timer)
{
    return (((timer->CTL & TIMER_CTL_OPMODE_Msk) != TIMER_MODE_MARK) &&
            (timer->CMP >= TIMER_COMPARE_MIN))
               ? 1U
               : 0U;
}

SPL_Status TIMER_StructInit(TIMER_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->prescaler = 1U;
    cfg->compare = TIMER_COMPARE_MAX;
    cfg->mode = TIMER_MODE_REPEAT;
    cfg->triggers = 0U;
    return SPL_OK;
}

SPL_Status TIMER_CalcPeriod(uint32_t clockHz, uint32_t periodUs, TIMER_InitTypeDef *cfg,
                            uint32_t *errorPpm)
{
    uint64_t scaled; /* kernel clocks of the period, times 10^6 */
    uint64_t got;
    uint64_t unit;
    uint32_t prescaler;
    uint32_t compare;

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    scaled = (uint64_t)clockHz * periodUs;
    /* the limits hold for the real period, not for the rounded one */
    if ((scaled < ((uint64_t)TIMER_COMPARE_MIN * TIMER_PPM)) ||
        (scaled > ((uint64_t)TIMER_PRESCALER_MAX * TIMER_COMPARE_MAX * TIMER_PPM)))
    {
        return SPL_ERR_PARAM; /* shorter than 2 counts or longer than 256 x 0xFFFFFF counts */
    }
    /* at most 256 by the limit above; the compare value of prescaler 256 fits 24 bits */
    prescaler = (uint32_t)(((scaled / TIMER_PPM) / ((uint64_t)TIMER_COMPARE_MAX + 1U)) + 1U);
    unit = (uint64_t)prescaler * TIMER_PPM;
    compare = (uint32_t)((scaled + (unit / 2U)) / unit);
    if (compare > TIMER_COMPARE_MAX)
    {
        /* just below a multiple of 2^24 counts the rounding passes 24 bits: next prescaler */
        prescaler++;
        unit = (uint64_t)prescaler * TIMER_PPM;
        compare = (uint32_t)((scaled + (unit / 2U)) / unit);
    }
    if (errorPpm != NULL)
    {
        got = compare * unit;
        *errorPpm =
            (uint32_t)((((got > scaled) ? (got - scaled) : (scaled - got)) * TIMER_PPM) / scaled);
    }
    cfg->prescaler = prescaler;
    cfg->compare = compare;
    return SPL_OK;
}

SPL_Status TIMER_Init(TIMER_T *timer, const TIMER_InitTypeDef *cfg)
{
    uint32_t ctl;

    SPL_REQUIRE(TIMER_ClockMask(timer) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(TIMER_ClockOn(timer) != 0U, SPL_ERR_STATE);
    if ((cfg->prescaler == 0U) || (cfg->prescaler > TIMER_PRESCALER_MAX) ||
        (TIMER_CompareValid(cfg->compare) == 0U) || (TIMER_ModeValid(cfg->mode) == 0U) ||
        ((cfg->triggers & ~TIMER_TRIGGERS_OFFERED) != 0U))
    {
        return SPL_ERR_PARAM; /* would spill into other fields, or an undefined compare value */
    }
    ctl = timer->CTL;
    if ((ctl & TIMER_CTL_CNTEN_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* running counter: stop it first */
    }
    if ((ctl & TIMER_CTL_ACTSTS_Msk) != 0U)
    {
        return SPL_BUSY; /* stop still in progress */
    }
    ctl = (ctl & TIMER_CTL_ICEDEBUG_Msk) | (cfg->mode << TIMER_CTL_OPMODE_Pos) |
          (cfg->prescaler - 1U);
    timer->TRGCTL = 0U;
    timer->ALTCTL = 0U; /* timer function, not PWM */
    timer->EXTCTL = 0U;
    timer->CTL = ctl;
    timer->CMP = cfg->compare;
    timer->CNT = 0U; /* any write clears count and prescaler */
    timer->INTSTS = TIMER_FLAGS_ALL;
    timer->EINTSTS = TIMER_EINTSTS_CAPIF_Msk;
    if ((timer->CTL != ctl) || (timer->CMP != cfg->compare))
    {
        timer->CTL = (ctl & TIMER_CTL_ICEDEBUG_Msk) | TIMER_MODE_MARK; /* TIMER_IsConfigured */
        return SPL_ERR_HW;                                             /* configuration not taken */
    }
    timer->TRGCTL = cfg->triggers;
    return SPL_OK;
}

SPL_Status TIMER_DeInit(TIMER_T *timer)
{
    SPL_REQUIRE(TIMER_ClockMask(timer) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(TIMER_ClockOn(timer) != 0U, SPL_ERR_STATE);
    timer->TRGCTL = 0U;
    timer->CTL = (timer->CTL & TIMER_CTL_ICEDEBUG_Msk) | TIMER_MODE_MARK;
    timer->INTSTS = TIMER_FLAGS_ALL;
    (void)timer->INTSTS; /* read-back: the clear has reached the register (METHOD 1.7) */
    if ((timer->CTL & TIMER_CTL_ACTSTS_Msk) != 0U)
    {
        return SPL_BUSY; /* stop still in progress */
    }
    return SPL_OK;
}

SPL_Status TIMER_StartCounter(TIMER_T *timer)
{
    uint32_t ctl;

    SPL_REQUIRE(TIMER_ClockMask(timer) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(TIMER_ClockOn(timer) != 0U, SPL_ERR_STATE);
    ctl = timer->CTL;
    if (((ctl & TIMER_CTL_CNTEN_Msk) != 0U) || (TIMER_IsConfigured(timer) == 0U) ||
        ((timer->INTSTS & TIMER_FLAG_TIMEOUT) != 0U))
    {
        return SPL_ERR_STATE; /* running, not configured, or an old time-out not taken */
    }
    if (((ctl & TIMER_CTL_ACTSTS_Msk) != 0U) || ((timer->CNT & TIMER_CNT_RSTACT_Msk) != 0U))
    {
        return SPL_BUSY; /* stop or clear still in progress */
    }
    timer->CTL = ctl | TIMER_CTL_CNTEN_Msk;
    if (((timer->CTL & TIMER_CTL_CNTEN_Msk) == 0U) && ((timer->INTSTS & TIMER_FLAG_TIMEOUT) == 0U))
    {
        return SPL_ERR_HW; /* not started (a finished one-shot has its flag set) */
    }
    return SPL_OK;
}

SPL_Status TIMER_StopCounter(TIMER_T *timer)
{
    SPL_REQUIRE(TIMER_ClockMask(timer) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(TIMER_ClockOn(timer) != 0U, SPL_ERR_STATE);
    timer->CTL &= ~TIMER_CTL_CNTEN_Msk;
    if ((timer->CTL & TIMER_CTL_CNTEN_Msk) != 0U)
    {
        return SPL_ERR_HW; /* still enabled */
    }
    return SPL_OK;
}

SPL_Status TIMER_IsRunning(TIMER_T *timer, uint8_t *running)
{
    SPL_REQUIRE(TIMER_ClockMask(timer) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(running != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(TIMER_ClockOn(timer) != 0U, SPL_ERR_STATE);
    *running = ((timer->CTL & (TIMER_CTL_CNTEN_Msk | TIMER_CTL_ACTSTS_Msk)) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status TIMER_SetCompare(TIMER_T *timer, uint32_t compare)
{
    SPL_REQUIRE(TIMER_ClockMask(timer) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(TIMER_ClockOn(timer) != 0U, SPL_ERR_STATE);
    if (TIMER_CompareValid(compare) == 0U)
    {
        return SPL_ERR_PARAM; /* 0 and 1 are forbidden by the TRM */
    }
    if (TIMER_IsConfigured(timer) == 0U)
    {
        return SPL_ERR_STATE; /* no good TIMER_Init */
    }
    timer->CMP = compare;
    if (timer->CMP != compare)
    {
        return SPL_ERR_HW; /* compare value not taken */
    }
    return SPL_OK;
}

SPL_Status TIMER_ReadCounter(TIMER_T *timer, uint32_t *count)
{
    uint32_t value;

    SPL_REQUIRE(TIMER_ClockMask(timer) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(count != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(TIMER_ClockOn(timer) != 0U, SPL_ERR_STATE);
    value = timer->CNT;
    if ((value & TIMER_CNT_RSTACT_Msk) != 0U)
    {
        return SPL_BUSY; /* clear in progress */
    }
    *count = value & TIMER_CNT_CNT_Msk;
    return SPL_OK;
}

SPL_Status TIMER_ClearCounter(TIMER_T *timer)
{
    SPL_REQUIRE(TIMER_ClockMask(timer) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(TIMER_ClockOn(timer) != 0U, SPL_ERR_STATE);
    if (TIMER_IsConfigured(timer) == 0U)
    {
        return SPL_ERR_STATE; /* no good TIMER_Init */
    }
    timer->CNT = 0U; /* any write clears count and prescaler */
    return SPL_OK;
}

SPL_Status TIMER_ReadFlags(TIMER_T *timer, uint32_t *flags)
{
    SPL_REQUIRE(TIMER_ClockMask(timer) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(TIMER_ClockOn(timer) != 0U, SPL_ERR_STATE);
    *flags = timer->INTSTS & TIMER_FLAGS_ALL;
    return SPL_OK;
}

SPL_Status TIMER_ClearFlags(TIMER_T *timer, uint32_t flags)
{
    SPL_REQUIRE(TIMER_ClockMask(timer) != 0U, SPL_ERR_PARAM);
    if (flags == 0U)
    {
        return SPL_ERR_PARAM; /* nothing would happen */
    }
    SPL_REQUIRE(TIMER_ClockOn(timer) != 0U, SPL_ERR_STATE);
    if ((flags & ~TIMER_FLAGS_ALL) != 0U)
    {
        return SPL_ERR_PARAM; /* reserved bit: never written */
    }
    timer->INTSTS = flags; /* write-1-to-clear: direct write of the mask */
    (void)timer->INTSTS;   /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status TIMER_InterruptConfig(TIMER_T *timer, uint32_t enable)
{
    uint32_t ctl;
    uint32_t bit;

    SPL_REQUIRE(TIMER_ClockMask(timer) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(TIMER_ClockOn(timer) != 0U, SPL_ERR_STATE);
    if (enable > 1U)
    {
        return SPL_ERR_PARAM; /* would spill into CNTEN */
    }
    ctl = timer->CTL;
    if (((enable != 0U) && (TIMER_IsConfigured(timer) == 0U)) ||
        (((ctl & TIMER_CTL_CNTEN_Msk) != 0U) && ((ctl & TIMER_CTL_OPMODE_Msk) == 0U)))
    {
        return SPL_ERR_STATE; /* no good TIMER_Init; running one-shot: the write could start it
                                 again */
    }
    bit = enable << TIMER_CTL_INTEN_Pos;
    timer->CTL = (ctl & ~TIMER_CTL_INTEN_Msk) | bit;
    if ((timer->CTL & TIMER_CTL_INTEN_Msk) != bit)
    {
        return SPL_ERR_HW; /* interrupt enable not taken */
    }
    return SPL_OK;
}
