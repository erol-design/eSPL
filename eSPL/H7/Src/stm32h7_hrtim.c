/* HRTIM1 driver, v0.5C core (Docs/v0.5_HRTIM_CONTRACT.md). No static state, no waits. Classes
 * (METHOD 1.11 / 1.12): argument checks and the bus clock check are SPL_REQUIRE (V, FULL only);
 * conditions that a hardware bit changes by itself (OENR, ISR flags) are plain returns (R); the
 * protection checks of the contract (G: running unit, locks, fault routing, dead time hazards, the
 * values that a field mask would turn into an unsafe code) are plain returns at every level. The
 * bits the driver does not own are written 0 (or kept as read) by every store: see the masks
 * below. */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_hrtim.h"

#define HR_PER_MIN 3U
#define HR_PER_MAX 0xFFDFU
#define HR_SRC_ALLOWED 0x001FF07CU /* PER, CMP1..4, TIMEVNT1..9 */
#define HR_SRC_TIMEVNT 0x001FF000U
#define HR_SRC_SOFT 0x00000001U    /* SST / SRT */
#define HR_OUT_FIELDS1 0x0000003AU /* POL1, IDLES1, FAULT1 */
#define HR_OUT_FIELDS2 0x003A0000U /* POL2, IDLES2, FAULT2 */
#define HR_OUT_DTEN 0x00000100U
#define HR_OUT_BME_BIT 1U
#define HR_TIMCR_CONT 0x00000008U
#define HR_TIMCR_RETRIG 0x00000010U
#define HR_TIMCR_REPU 0x00020000U
#define HR_TIMCR_RSTU 0x00040000U
#define HR_TIMCR_PREEN 0x08000000U
#define HR_DTR_LOCKS 0xC000C000U /* DTRSLK, DTRLK, DTFSLK, DTFLK */
#define HR_FLT_ALL 0x1FU
#define HR_FLTR_LCK 0x80000000U
#define HR_FLTIN_E_ALL1 0x01010101U /* FLT1E..FLT4E of FLTINR1 */
#define HR_FLTIN_LCK 0x80U
#define HR_MCR_TCEN_POS 17U
#define HR_CR1_UDIS_POS 1U
#define HR_CR2_SWU_POS 1U
#define HR_CR2_RST_POS 9U
#define HR_TIMICR_MASK 0x7FDFU
#define HR_ICR_MASK 0x2003FU
#define HR_ISR_SYSFLT 0x20U

/* CCL-2 YAP-03: the hand-written unit count must match the device header array. */
_Static_assert(HRTIM_TIMER_COUNT == (sizeof(((HRTIM_TypeDef *)0)->sTimerxRegs) /
                                     sizeof(HRTIM_Timerx_TypeDef)),
               "HRTIM_TIMER_COUNT must equal the sTimerxRegs array size");

static HRTIM_Timerx_TypeDef *Hr_T(uint32_t t)
{
    return &HRTIM1->sTimerxRegs[t % HRTIM_TIMER_COUNT];
}

/* Pure helpers (Tools/pure_checks.txt): constant arithmetic and plain register reads of HRTIM and
 * RCC_APB2ENR; no store, no read with a side effect (HRTIM has none). */

static uint32_t Hr_ClockOn(void)
{
    return ((RCC->APB2ENR & RCC_APB2ENR_HRTIMEN) != 0U) ? 1U : 0U;
}

static uint32_t Hr_Running(uint32_t t)
{
    return ((HRTIM1->sMasterRegs.MCR & (1U << (HR_MCR_TCEN_POS + (t % HRTIM_TIMER_COUNT)))) != 0U)
               ? 1U
               : 0U;
}

/* any unit of the mask satisfies a per-unit predicate: loops are written out in the callers */

static uint32_t Hr_UnitOutputs(uint32_t t)
{
    return 3U << (2U * (t % HRTIM_TIMER_COUNT));
}

static uint32_t Hr_Ckpsc(uint32_t t)
{
    return Hr_T(t)->TIMxCR & 7U;
}

static uint32_t Hr_UsesTimevnt(uint32_t t)
{
    HRTIM_Timerx_TypeDef *tm = Hr_T(t);

    return (((tm->SETx1R | tm->RSTx1R | tm->SETx2R | tm->RSTx2R) & HR_SRC_TIMEVNT) != 0U) ? 1U : 0U;
}

static uint32_t Hr_FaultState(uint32_t t, uint32_t o)
{
    return (Hr_T(t)->OUTxR >> ((o == 1U) ? 4U : 20U)) & 3U;
}

static uint32_t Hr_IdleLevel(uint32_t t, uint32_t o)
{
    return (Hr_T(t)->OUTxR >> ((o == 1U) ? 3U : 19U)) & 1U;
}

static uint32_t Hr_Dten(uint32_t t)
{
    return ((Hr_T(t)->OUTxR & HR_OUT_DTEN) != 0U) ? 1U : 0U;
}

static uint32_t Hr_AnyFaultArmed(void)
{
    return (((HRTIM1->sCommonRegs.FLTINR1 & HR_FLTIN_E_ALL1) != 0U) ||
            ((HRTIM1->sCommonRegs.FLTINR2 & 1U) != 0U))
               ? 1U
               : 0U;
}

/* dead time prescaler code (DTPRSC 3..7; a total map: no input reaches a reserved code) */
static uint32_t Hr_DtprscCode(uint32_t divider)
{
    uint32_t c = 7U;

    if (divider == 1U)
    {
        c = 3U;
    }
    else if (divider == 2U)
    {
        c = 4U;
    }
    else if (divider == 4U)
    {
        c = 5U;
    }
    else if (divider == 8U)
    {
        c = 6U;
    }
    else
    {
        /* 16 and anything else: the longest tDTG */
    }
    return c;
}

/* clock prescaler code (CKPSC 5..7; a total map) */
static uint32_t Hr_CkpscCode(uint32_t divider)
{
    return (divider == 1U) ? 5U : ((divider == 2U) ? 6U : 7U);
}

static uint32_t Hr_DividerOk(uint32_t d)
{
    return ((d == 1U) || (d == 2U) || (d == 4U)) ? 1U : 0U;
}

static uint32_t Hr_DtgDividerOk(uint32_t d)
{
    return ((d == 1U) || (d == 2U) || (d == 4U) || (d == 8U) || (d == 16U)) ? 1U : 0U;
}

static uint32_t Hr_PeriodOk(uint32_t p)
{
    return ((p >= HR_PER_MIN) && (p <= HR_PER_MAX)) ? 1U : 0U;
}

static volatile uint32_t *Hr_Cmp(uint32_t t, uint32_t unit)
{
    HRTIM_Timerx_TypeDef *tm = Hr_T(t);

    switch (unit)
    {
    case 1U:
        return &tm->CMP1xR;
    case 2U:
        return &tm->CMP2xR;
    case 3U:
        return &tm->CMP3xR;
    default:
        return &tm->CMP4xR;
    }
}

static volatile uint32_t *Hr_Set(uint32_t t, uint32_t o)
{
    return (o == 1U) ? &Hr_T(t)->SETx1R : &Hr_T(t)->SETx2R;
}

static volatile uint32_t *Hr_Rst(uint32_t t, uint32_t o)
{
    return (o == 1U) ? &Hr_T(t)->RSTx1R : &Hr_T(t)->RSTx2R;
}

/* FLTINRx register and shift of fault input n (1..5) */
static volatile uint32_t *Hr_FltReg(uint32_t n)
{
    return (n <= 4U) ? &HRTIM1->sCommonRegs.FLTINR1 : &HRTIM1->sCommonRegs.FLTINR2;
}

static uint32_t Hr_FltShift(uint32_t n)
{
    return (n <= 4U) ? ((n - 1U) * 8U) : 0U;
}

/* A fault input of FLTINRx is routed by some unit (FLTxR.FLTnEN). */
static uint32_t Hr_FaultRouted(uint32_t n)
{
    uint32_t t;

    for (t = 0U; t < HRTIM_TIMER_COUNT; t++)
    {
        if ((Hr_T(t)->FLTxR & (1U << (n - 1U))) != 0U)
        {
            return 1U;
        }
    }
    return 0U;
}

SPL_Status HRTIM_TimerInit(uint32_t timer, const HRTIM_TimerInitTypeDef *cfg)
{
    HRTIM_Timerx_TypeDef *tm;

    SPL_REQUIRE(timer < HRTIM_TIMER_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_DividerOk(cfg->divider) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_PeriodOk(cfg->period) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->repetition <= 255U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->continuous <= 1U) && (cfg->retrigger <= 1U) && (cfg->preload <= 1U) &&
                    (cfg->update_on_rep <= 1U) && (cfg->update_on_reset <= 1U),
                SPL_ERR_PARAM);
    SPL_REQUIRE(!((cfg->continuous != 0U) && (cfg->retrigger != 0U)), SPL_ERR_PARAM);
    SPL_REQUIRE(
        !((cfg->continuous == 0U) && (cfg->update_on_rep != 0U) && (cfg->update_on_reset == 0U)),
        SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    if (Hr_Running(timer) != 0U)
    {
        return SPL_ERR_STATE; /* G: CKPSC does not change under a running unit */
    }
    tm = Hr_T(timer);
    tm->TIMxCR = Hr_CkpscCode(cfg->divider) | (((cfg->continuous & 1U) != 0U) ? HR_TIMCR_CONT : 0U) |
                 (((cfg->retrigger & 1U) != 0U) ? HR_TIMCR_RETRIG : 0U) |
                 (((cfg->update_on_rep & 1U) != 0U) ? HR_TIMCR_REPU : 0U) |
                 (((cfg->update_on_reset & 1U) != 0U) ? HR_TIMCR_RSTU : 0U) |
                 (((cfg->preload & 1U) != 0U) ? HR_TIMCR_PREEN : 0U);
    tm->PERxR = cfg->period & 0xFFFFU;
    tm->REPxR = cfg->repetition & 0xFFU;
    tm->CNTxR = 0U; /* a stopped counter keeps its old value: restart from zero */
    return SPL_OK;
}

SPL_Status HRTIM_SetPeriod(uint32_t timer, uint32_t period)
{
    HRTIM_Timerx_TypeDef *tm;
    uint32_t cr;

    SPL_REQUIRE(timer < HRTIM_TIMER_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_PeriodOk(period) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    tm = Hr_T(timer);
    if (period < (tm->PERxR & 0xFFFFU))
    {
        cr = tm->TIMxCR;
        if (Hr_Running(timer) != 0U)
        {
            /* a smaller period under a running counter: only a hardware update event (repetition
             * or reset, with preload) comes with the counter at zero */
            if (!(((cr & HR_TIMCR_PREEN) != 0U) && ((cr & (HR_TIMCR_REPU | HR_TIMCR_RSTU)) != 0U)))
            {
                return SPL_ERR_STATE; /* G */
            }
        }
        else if ((tm->CNTxR & 0xFFFFU) > period)
        {
            return SPL_ERR_STATE; /* G: the stopped counter keeps its value and would overflow */
        }
        else
        {
            /* stopped and the counter is below the new period */
        }
    }
    tm->PERxR = period & 0xFFFFU;
    return SPL_OK;
}

SPL_Status HRTIM_SetCompare(uint32_t timer, uint32_t unit, uint32_t value)
{
    SPL_REQUIRE(timer < HRTIM_TIMER_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE((unit >= 1U) && (unit <= 4U), SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_PeriodOk(value) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    *Hr_Cmp(timer, unit) = value & 0xFFFFU;
    return SPL_OK;
}

SPL_Status HRTIM_OutputConfig(uint32_t timer, uint32_t output, const HRTIM_OutputTypeDef *cfg)
{
    HRTIM_Timerx_TypeDef *tm;
    uint32_t shift;
    uint32_t keep;
    uint32_t fields;
    uint32_t out;
    uint32_t obit;

    SPL_REQUIRE(timer < HRTIM_TIMER_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE((output >= 1U) && (output <= 2U), SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(((cfg->set_sources & ~HR_SRC_ALLOWED) == 0U) &&
                    ((cfg->reset_sources & ~HR_SRC_ALLOWED) == 0U),
                SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->set_sources & cfg->reset_sources) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->polarity <= 1U) && (cfg->idle_level <= 1U), SPL_ERR_PARAM);
    if (cfg->fault_state > 3U)
    {
        return SPL_ERR_PARAM; /* G: 4 would mask to NONE (no protection) */
    }
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!((output == 2U) && (Hr_Dten(timer) != 0U) &&
                  ((cfg->set_sources | cfg->reset_sources) != 0U)),
                SPL_ERR_STATE);
    tm = Hr_T(timer);
    if ((Hr_Running(timer) != 0U) || ((tm->FLTxR & HR_FLT_ALL) != 0U) ||
        ((HRTIM1->sCommonRegs.BMCR & HR_OUT_BME_BIT) != 0U))
    {
        return SPL_ERR_STATE; /* G: running unit, a routed fault, burst mode */
    }
    obit = HRTIM_OUTPUT_BIT(timer, output);
    if (((HRTIM1->sCommonRegs.OENR & obit) != 0U) ||
        (((HRTIM1->sCommonRegs.ODSR & obit) != 0U) && ((HRTIM1->sCommonRegs.OENR & obit) == 0U)))
    {
        return SPL_ERR_STATE; /* R: the output is enabled or in the FAULT state */
    }
    shift = (output == 1U) ? 0U : 16U;
    keep = HR_OUT_DTEN | ((output == 1U) ? HR_OUT_FIELDS2 : HR_OUT_FIELDS1);
    fields = (((cfg->polarity & 1U) << 1U) | ((cfg->idle_level & 1U) << 3U) |
              ((cfg->fault_state & 3U) << 4U))
             << shift;
    out = (tm->OUTxR & keep) | fields;
    /* G: dead time with an active IDLE or FAULT level drives both switches */
    if (((out & HR_OUT_DTEN) != 0U) && ((((out >> 3U) & 1U) != 0U) || (((out >> 19U) & 1U) != 0U) ||
                                        (((out >> 4U) & 3U) == 1U) || (((out >> 20U) & 3U) == 1U)))
    {
        return SPL_ERR_STATE;
    }
    *Hr_Set(timer, output) = cfg->set_sources & (uint32_t)HR_SRC_ALLOWED;
    *Hr_Rst(timer, output) = cfg->reset_sources & (uint32_t)HR_SRC_ALLOWED;
    tm->OUTxR = out;
    return SPL_OK;
}

SPL_Status HRTIM_DeadTimeConfig(uint32_t timer, const HRTIM_DeadTimeTypeDef *cfg)
{
    HRTIM_Timerx_TypeDef *tm;
    uint32_t out;

    SPL_REQUIRE(timer < HRTIM_TIMER_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->enable == 0U) || (Hr_DtgDividerOk(cfg->dtg_divider) != 0U), SPL_ERR_PARAM);
    if (cfg->enable > 1U)
    {
        return SPL_ERR_PARAM; /* G: 2 would mask to DTEN = 0 (the dead time silently removed) */
    }
    if ((cfg->enable == 1U) && ((cfg->rising < 1U) || (cfg->rising > 511U) || (cfg->falling < 1U) ||
                                (cfg->falling > 511U)))
    {
        return SPL_ERR_PARAM; /* G: zero lets both switches conduct on one edge */
    }
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    tm = Hr_T(timer);
    SPL_REQUIRE(!((cfg->enable == 1U) && ((tm->SETx2R | tm->RSTx2R) != 0U)), SPL_ERR_STATE);
    if ((Hr_Running(timer) != 0U) || ((tm->DTxR & HR_DTR_LOCKS) != 0U) ||
        ((HRTIM1->sCommonRegs.BMCR & HR_OUT_BME_BIT) != 0U))
    {
        return SPL_ERR_STATE; /* G: running unit, a lock bit, burst mode */
    }
    if ((HRTIM1->sCommonRegs.OENR & Hr_UnitOutputs(timer)) != 0U)
    {
        return SPL_ERR_STATE; /* R: an output of the unit is enabled */
    }
    if ((cfg->enable == 1U) &&
        ((Hr_IdleLevel(timer, 1U) != 0U) || (Hr_IdleLevel(timer, 2U) != 0U) ||
         (Hr_FaultState(timer, 1U) == HRTIM_FAULT_STATE_ACTIVE) ||
         (Hr_FaultState(timer, 2U) == HRTIM_FAULT_STATE_ACTIVE)))
    {
        return SPL_ERR_STATE; /* G: an active IDLE / FAULT level is driven without dead time */
    }
    if (cfg->enable == 1U)
    {
        tm->DTxR = (cfg->rising & 0x1FFU) | (Hr_DtprscCode(cfg->dtg_divider) << 10U) |
                   ((cfg->falling & 0x1FFU) << 16U);
    }
    out =
        (tm->OUTxR & (HR_OUT_FIELDS1 | HR_OUT_FIELDS2)) | ((cfg->enable == 1U) ? HR_OUT_DTEN : 0U);
    tm->OUTxR = out;
    return SPL_OK;
}

SPL_Status HRTIM_SetOutputLevel(uint32_t timer, uint32_t output, uint8_t active)
{
    SPL_REQUIRE(timer < HRTIM_TIMER_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE((output >= 1U) && (output <= 2U), SPL_ERR_PARAM);
    SPL_REQUIRE(active <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!((Hr_Dten(timer) != 0U) && (output == 2U)), SPL_ERR_STATE);
    if (active != 0U)
    {
        *Hr_Set(timer, output) = *Hr_Set(timer, output) | HR_SRC_SOFT;
    }
    else
    {
        *Hr_Rst(timer, output) = *Hr_Rst(timer, output) | HR_SRC_SOFT;
    }
    return SPL_OK;
}

SPL_Status HRTIM_FaultInputConfig(uint32_t fault, const HRTIM_FaultInputTypeDef *cfg)
{
    volatile uint32_t *reg;
    uint32_t sh;
    uint32_t cur;
    uint32_t fields;

    SPL_REQUIRE((fault >= 1U) && (fault <= 5U), SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if ((cfg->source > 1U) || (cfg->polarity > 1U) || (cfg->arm > 1U))
    {
        return SPL_ERR_PARAM; /* G: a field mask would turn these into a different setting */
    }
    SPL_REQUIRE(cfg->filter <= 15U, SPL_ERR_PARAM);
    if ((cfg->source == 1U) && (fault > 2U))
    {
        return SPL_ERR_PARAM; /* G: FLT3..5 have no comparator: no signal would ever come */
    }
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    reg = Hr_FltReg(fault);
    sh = Hr_FltShift(fault);
    cur = (*reg >> sh) & 0xFFU;
    if (((cur & HR_FLTIN_LCK) != 0U) || (Hr_FaultRouted(fault) != 0U) ||
        (((cur & 1U) != 0U) && (cfg->arm == 1U)))
    {
        return SPL_ERR_STATE; /* G: locked, routed (the protection would open), armed (off first) */
    }
    if (((cur & 1U) != 0U) && (cfg->arm == 0U))
    {
        *reg = *reg & ~(1U << sh); /* switch the armed input off, the other fields stay */
        return SPL_OK;
    }
    fields = ((cfg->polarity & 1U) << 1U) | ((cfg->source & 1U) << 2U) | ((cfg->filter & 0xFU) << 3U);
    *reg = (*reg & ~(0x7FU << sh)) | (fields << sh); /* FLTnE = 0, FLTnLCK untouched */
    if (cfg->arm == 1U)
    {
        *reg = *reg | (1U << sh);
        if ((*reg & (1U << sh)) == 0U)
        {
            return SPL_ERR_HW; /* R: the input did not switch on (the fields are written) */
        }
    }
    return SPL_OK;
}

SPL_Status HRTIM_SetFaultSampling(uint32_t div)
{
    SPL_REQUIRE(div <= 3U, SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    if (Hr_AnyFaultArmed() != 0U)
    {
        return SPL_ERR_STATE; /* G: FLTSD is written before any FLTnE */
    }
    HRTIM1->sCommonRegs.FLTINR2 = (HRTIM1->sCommonRegs.FLTINR2 & ~(3U << 24U)) | ((div & 3U) << 24U);
    return SPL_OK;
}

SPL_Status HRTIM_FaultRouteConfig(uint32_t timer, uint32_t fault_mask)
{
    HRTIM_Timerx_TypeDef *tm;
    uint32_t n;
    uint32_t none1;
    uint32_t none2;

    SPL_REQUIRE(timer < HRTIM_TIMER_COUNT, SPL_ERR_PARAM);
    if (fault_mask > HR_FLT_ALL)
    {
        return SPL_ERR_PARAM; /* G: 0x30 would narrow silently to FLT5 only */
    }
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    tm = Hr_T(timer);
    if ((tm->FLTxR & HR_FLTR_LCK) != 0U)
    {
        return SPL_ERR_STATE; /* G */
    }
    if ((HRTIM1->sCommonRegs.OENR & Hr_UnitOutputs(timer)) != 0U)
    {
        return SPL_ERR_STATE; /* R: narrowing the protection under a running output */
    }
    for (n = 1U; n <= 5U; n++)
    {
        if (((fault_mask & (1U << (n - 1U))) != 0U) &&
            (((*Hr_FltReg(n) >> Hr_FltShift(n)) & 1U) == 0U))
        {
            return SPL_ERR_STATE; /* G: the input circuit is off: the route protects nothing */
        }
    }
    none1 = (Hr_FaultState(timer, 1U) == HRTIM_FAULT_STATE_NONE) ? 1U : 0U;
    none2 = (Hr_FaultState(timer, 2U) == HRTIM_FAULT_STATE_NONE) ? 1U : 0U;
    if ((fault_mask != 0U) && ((none1 != 0U) && (none2 != 0U)))
    {
        return SPL_ERR_STATE; /* G: an unprotected output behind a route */
    }
    if ((fault_mask != 0U) && (Hr_Dten(timer) != 0U) && ((none1 != 0U) || (none2 != 0U)))
    {
        return SPL_ERR_STATE; /* G: a half protected complementary pair */
    }
    tm->FLTxR = fault_mask & HR_FLT_ALL;
    return SPL_OK;
}

SPL_Status HRTIM_EnableUpdates(uint32_t timer_mask)
{
    SPL_REQUIRE((timer_mask >= 1U) && (timer_mask <= HRTIM_TIMER_ALL), SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    HRTIM1->sCommonRegs.CR1 =
        HRTIM1->sCommonRegs.CR1 & ~((timer_mask & HRTIM_TIMER_ALL) << HR_CR1_UDIS_POS);
    return SPL_OK;
}

SPL_Status HRTIM_DisableUpdates(uint32_t timer_mask)
{
    SPL_REQUIRE((timer_mask >= 1U) && (timer_mask <= HRTIM_TIMER_ALL), SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    HRTIM1->sCommonRegs.CR1 =
        HRTIM1->sCommonRegs.CR1 | ((timer_mask & HRTIM_TIMER_ALL) << HR_CR1_UDIS_POS);
    return SPL_OK;
}

SPL_Status HRTIM_GenerateUpdate(uint32_t timer_mask)
{
    uint32_t t;

    SPL_REQUIRE((timer_mask >= 1U) && (timer_mask <= HRTIM_TIMER_ALL), SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    for (t = 0U; t < HRTIM_TIMER_COUNT; t++)
    {
        HRTIM_Timerx_TypeDef *tm = Hr_T(t);

        /* G: a preloaded period below the running counter would become active under it */
        if (((timer_mask & (1U << t)) != 0U) && (Hr_Running(t) != 0U) &&
            ((tm->TIMxCR & HR_TIMCR_PREEN) != 0U) &&
            ((tm->PERxR & 0xFFFFU) < (tm->CNTxR & 0xFFFFU)))
        {
            return SPL_ERR_STATE;
        }
    }
    HRTIM1->sCommonRegs.CR2 = (timer_mask & HRTIM_TIMER_ALL) << HR_CR2_SWU_POS;
    return SPL_OK;
}

SPL_Status HRTIM_GenerateCounterReset(uint32_t timer_mask)
{
    uint32_t t;

    SPL_REQUIRE((timer_mask >= 1U) && (timer_mask <= HRTIM_TIMER_ALL), SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    for (t = 0U; t < HRTIM_TIMER_COUNT; t++)
    {
        SPL_REQUIRE(!(((timer_mask & (1U << t)) != 0U) && (Hr_Running(t) == 0U)), SPL_ERR_STATE);
    }
    HRTIM1->sCommonRegs.CR2 = (timer_mask & HRTIM_TIMER_ALL) << HR_CR2_RST_POS;
    return SPL_OK;
}

SPL_Status HRTIM_StartCounter(uint32_t timer_mask)
{
    uint32_t t;
    uint32_t u;
    uint32_t live;
    uint32_t any_vnt = 0U;

    SPL_REQUIRE((timer_mask >= 1U) && (timer_mask <= HRTIM_TIMER_ALL), SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    live = timer_mask;
    for (t = 0U; t < HRTIM_TIMER_COUNT; t++)
    {
        if (Hr_Running(t) != 0U)
        {
            live |= (1U << t);
        }
    }
    for (t = 0U; t < HRTIM_TIMER_COUNT; t++)
    {
        HRTIM_Timerx_TypeDef *tm = Hr_T(t);
        uint32_t in_mask = ((timer_mask & (1U << t)) != 0U) ? 1U : 0U;

        if ((live & (1U << t)) != 0U)
        {
            if (Hr_UsesTimevnt(t) != 0U)
            {
                any_vnt = 1U;
            }
        }
        if (in_mask == 0U)
        {
            continue;
        }
        SPL_REQUIRE((HRTIM1->sCommonRegs.CR1 & (1U << (HR_CR1_UDIS_POS + t))) == 0U, SPL_ERR_STATE);
        SPL_REQUIRE((HRTIM1->sCommonRegs.CR1 & 1U) == 0U, SPL_ERR_STATE);
        if ((Hr_Running(t) == 0U) && ((tm->CNTxR & 0xFFFFU) > (tm->PERxR & 0xFFFFU)))
        {
            return SPL_ERR_STATE; /* G: a stopped counter above its period would overflow */
        }
        if ((Hr_Dten(t) != 0U) &&
            (((tm->DTxR & 0x1FFU) == 0U) || (((tm->DTxR >> 16U) & 0x1FFU) == 0U)))
        {
            return SPL_ERR_STATE; /* G: a complementary pair without dead time */
        }
    }
    if (any_vnt != 0U)
    {
        for (t = 0U; t < HRTIM_TIMER_COUNT; t++)
        {
            for (u = 0U; u < HRTIM_TIMER_COUNT; u++)
            {
                SPL_REQUIRE(!(((live & (1U << t)) != 0U) && ((live & (1U << u)) != 0U) &&
                              (Hr_Ckpsc(t) != Hr_Ckpsc(u))),
                            SPL_ERR_STATE);
            }
        }
    }
    HRTIM1->sMasterRegs.MCR =
        HRTIM1->sMasterRegs.MCR | ((timer_mask & HRTIM_TIMER_ALL) << HR_MCR_TCEN_POS);
    return SPL_OK;
}

SPL_Status HRTIM_StopCounter(uint32_t timer_mask)
{
    uint32_t t;

    SPL_REQUIRE((timer_mask >= 1U) && (timer_mask <= HRTIM_TIMER_ALL), SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    for (t = 0U; t < HRTIM_TIMER_COUNT; t++)
    {
        if (((timer_mask & (1U << t)) != 0U) &&
            ((HRTIM1->sCommonRegs.OENR & Hr_UnitOutputs(t)) != 0U))
        {
            return SPL_ERR_STATE; /* R: the output would freeze at its last RUN level */
        }
    }
    HRTIM1->sMasterRegs.MCR =
        HRTIM1->sMasterRegs.MCR & ~((timer_mask & HRTIM_TIMER_ALL) << HR_MCR_TCEN_POS);
    return SPL_OK;
}

SPL_Status HRTIM_EnableOutputs(uint32_t mask)
{
    uint32_t t;
    uint32_t o;
    uint32_t isr;

    SPL_REQUIRE((mask >= 1U) && (mask <= HRTIM_OUTPUT_ALL), SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    isr = HRTIM1->sCommonRegs.ISR;
    for (t = 0U; t < HRTIM_TIMER_COUNT; t++)
    {
        if ((mask & Hr_UnitOutputs(t)) != 0U)
        {
            /* R: an unaccepted fault flag of an input this unit routes */
            if ((isr & Hr_T(t)->FLTxR & HR_FLT_ALL) != 0U)
            {
                return SPL_ERR_STATE;
            }
            for (o = 1U; o <= 2U; o++)
            {
                if (((mask & HRTIM_OUTPUT_BIT(t, o)) != 0U) && ((isr & HR_ISR_SYSFLT) != 0U) &&
                    (Hr_FaultState(t, o) != HRTIM_FAULT_STATE_NONE))
                {
                    return SPL_ERR_STATE; /* R: an unaccepted system fault flag */
                }
            }
        }
    }
    HRTIM1->sCommonRegs.OENR = mask & HRTIM_OUTPUT_ALL;
    return SPL_OK;
}

SPL_Status HRTIM_DisableOutputs(uint32_t mask)
{
    SPL_REQUIRE((mask >= 1U) && (mask <= HRTIM_OUTPUT_ALL), SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    HRTIM1->sCommonRegs.ODISR = mask & HRTIM_OUTPUT_ALL;
    return SPL_OK;
}

SPL_Status HRTIM_GetOutputStatus(uint32_t *run, uint32_t *fault)
{
    uint32_t oenr;
    uint32_t odsr;

    SPL_REQUIRE((run != NULL) && (fault != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    oenr = HRTIM1->sCommonRegs.OENR;
    odsr = HRTIM1->sCommonRegs.ODSR;
    *run = oenr & HRTIM_OUTPUT_ALL;
    *fault = odsr & ~oenr & HRTIM_OUTPUT_ALL;
    return SPL_OK;
}

SPL_Status HRTIM_GetFlags(uint32_t timer, uint32_t *flags)
{
    SPL_REQUIRE(timer < HRTIM_TIMER_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    *flags = Hr_T(timer)->TIMxISR;
    return SPL_OK;
}

SPL_Status HRTIM_ClearFlags(uint32_t timer, uint32_t flags)
{
    SPL_REQUIRE(timer < HRTIM_TIMER_COUNT, SPL_ERR_PARAM);
    SPL_REQUIRE((flags != 0U) && ((flags & ~HRTIM_TIMFLAG_ALL) == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    Hr_T(timer)->TIMxICR = flags & HR_TIMICR_MASK;
    (void)Hr_T(timer)->TIMxISR; /* METHOD 1.7: the clear has reached the peripheral before return */
    return SPL_OK;
}

SPL_Status HRTIM_GetCommonFlags(uint32_t *flags)
{
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    *flags = HRTIM1->sCommonRegs.ISR;
    return SPL_OK;
}

SPL_Status HRTIM_ClearCommonFlags(uint32_t flags)
{
    SPL_REQUIRE((flags != 0U) && ((flags & ~HRTIM_FLAG_ALL) == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(Hr_ClockOn() != 0U, SPL_ERR_STATE);
    HRTIM1->sCommonRegs.ICR = flags & HR_ICR_MASK;
    (void)HRTIM1->sCommonRegs.ISR; /* METHOD 1.7 */
    return SPL_OK;
}
