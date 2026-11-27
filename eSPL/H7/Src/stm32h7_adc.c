/* ADC driver, v0.7 (Docs/v0.7_ADC_CONTRACT.md). Regular group only. No static state, no waits. Classes (METHOD 1.12):
 * argument checks are SPL_REQUIRE (PARAM, FULL only); every STATE / BUSY / WOULD_BLOCK / ERR_HW answer that depends on a
 * hardware-changed bit (ADEN, ADSTART, ADCAL, ADDIS, ADSTP, LDORDY, OVR) is a plain return at every level. ADC_CR is
 * stored as (CR read & rw bits) | one command. */
#define SPL_LIBRARY_BUILD 1
#include <stddef.h>
#include "stm32h7_adc.h"
#include "stm32h7_dbgmcu.h"

#define ADC_CR_RW_MASK                                                                             \
    (ADC_CR_ADCALDIF | ADC_CR_DEEPPWD | ADC_CR_ADVREGEN | ADC_CR_LINCALRDYW6 | ADC_CR_LINCALRDYW5 | \
     ADC_CR_LINCALRDYW4 | ADC_CR_LINCALRDYW3 | ADC_CR_LINCALRDYW2 | ADC_CR_LINCALRDYW1 |            \
     ADC_CR_ADCALLIN | ADC_CR_BOOST_Msk)
#define ADC_CR_PENDING (ADC_CR_ADDIS | ADC_CR_ADSTP | ADC_CR_JADSTP | ADC_CR_ADCAL)
#define ADC_NONE 0xFFFFFFFFU
#define ADC_CH_MAX 19U
#define ADC_THR_MAX 0x03FFFFFFU
#define ADC_FLAGS_READ 0x17FFU
#define ADC_REV_X 0x2001U

static uint32_t Adc_Valid(const ADC_TypeDef *adc)
{
    return ((adc == ADC1) || (adc == ADC2) || (adc == ADC3)) ? 1U : 0U;
}

static ADC_Common_TypeDef *Adc_Common(const ADC_TypeDef *adc)
{
    return (adc == ADC3) ? ADC3_COMMON : ADC12_COMMON;
}

/* ---- pure helpers ---- */

uint32_t ADC_BoostCode(uint32_t analog_hz)
{
    uint32_t code = ADC_NONE;

    if (analog_hz != 0U)
    {
        if (analog_hz <= 6250000U)
        {
            code = 0U;
        }
        else if (analog_hz <= 12500000U)
        {
            code = 1U;
        }
        else if (analog_hz <= 25000000U)
        {
            code = 2U;
        }
        else if (analog_hz <= 50000000U)
        {
            code = 3U;
        }
        else
        {
            /* above the BOOST table */
        }
    }
    return code;
}

/* differential channel -> channel whose pad is its negative input (RM Figure 138..140, p.936) */
uint32_t ADC_DiffNegChannel(const ADC_TypeDef *adc, uint32_t ch)
{
    uint32_t k = ADC_NONE;

    switch (ch)
    {
    case 1U:
        k = 0U;
        break;
    case 2U:
        k = 6U;
        break;
    case 3U:
        k = 7U;
        break;
    case 4U:
        k = 8U;
        break;
    case 5U:
        k = 9U;
        break;
    case 10U:
        k = 11U;
        break;
    case 11U:
        k = 12U;
        break;
    case 12U:
        k = (adc == ADC3) ? ADC_NONE : 13U;
        break;
    case 13U:
        k = (adc == ADC3) ? 14U : ADC_NONE;
        break;
    case 14U:
        k = (adc == ADC3) ? 15U : ADC_NONE;
        break;
    case 15U:
        k = (adc == ADC3) ? 16U : ADC_NONE;
        break;
    case 16U:
        k = (adc == ADC1) ? 17U : ADC_NONE; /* ADC2 16 / 17 are DAC channels, ADC3 16 has no partner */
        break;
    case 18U:
        k = ((adc == ADC1) || (adc == ADC2)) ? 19U : ADC_NONE;
        break;
    default:
        break;
    }
    return k;
}

/* ---- state predicates ---- */

/* 1 when a state the driver does not manage is set (injected group, queue, dual mode) */
static uint32_t Adc_Foreign(const ADC_TypeDef *a)
{
    uint32_t cr = a->CR;
    uint32_t ccr = Adc_Common(a)->CCR;

    return (((cr & (ADC_CR_JADSTART | ADC_CR_JADSTP)) != 0U) || ((a->CFGR & ADC_CFGR_JQDIS) == 0U) ||
            ((ccr & (ADC_CCR_DUAL_Msk | ADC_CCR_DAMDF_Msk)) != 0U))
               ? 1U
               : 0U;
}

/* Idle: pending commands BUSY, ADEN / ADSTART set STATE, foreign state STATE */
static SPL_Status Adc_Idle(const ADC_TypeDef *a)
{
    uint32_t cr = a->CR;

    if ((cr & ADC_CR_PENDING) != 0U)
    {
        return SPL_BUSY;
    }
    if (((cr & (ADC_CR_ADSTART | ADC_CR_ADEN)) != 0U) || (Adc_Foreign(a) != 0U))
    {
        return SPL_ERR_STATE;
    }
    return SPL_OK;
}

/* NoConv: no regular conversion (ADSTART = 0), nothing pending, no foreign state */
static SPL_Status Adc_NoConv(const ADC_TypeDef *a)
{
    uint32_t cr = a->CR;

    if ((cr & ADC_CR_ADSTART) != 0U)
    {
        return ((cr & ADC_CR_ADSTP) != 0U) ? SPL_BUSY : SPL_ERR_STATE;
    }
    if ((cr & (ADC_CR_ADDIS | ADC_CR_ADCAL)) != 0U)
    {
        return SPL_BUSY;
    }
    return (Adc_Foreign(a) != 0U) ? SPL_ERR_STATE : SPL_OK;
}

/* 1 when the ADC kernel / bus clock path can run: CKMODE != 0 (adc_sclk) or ADCSEL = per_ck with its source ready */
static uint32_t Adc_ClockValid(const ADC_TypeDef *a)
{
    uint32_t ok = 0U;
    uint32_t cr = RCC->CR;
    uint32_t per = (RCC->D1CCIPR & RCC_D1CCIPR_CKPERSEL_Msk) >> RCC_D1CCIPR_CKPERSEL_Pos;

    if ((Adc_Common(a)->CCR & ADC_CCR_CKMODE_Msk) != 0U)
    {
        ok = 1U;
    }
    else if (((RCC->D3CCIPR & RCC_D3CCIPR_ADCSEL_Msk) >> RCC_D3CCIPR_ADCSEL_Pos) == 2U)
    {
        if (per == 0U)
        {
            ok = (((cr & RCC_CR_HSION) != 0U) && ((cr & RCC_CR_HSIRDY) != 0U)) ? 1U : 0U;
        }
        else if (per == 1U)
        {
            ok = (((cr & RCC_CR_CSION) != 0U) && ((cr & RCC_CR_CSIRDY) != 0U)) ? 1U : 0U;
        }
        else if (per == 2U)
        {
            ok = (((cr & RCC_CR_HSEON) != 0U) && ((cr & RCC_CR_HSERDY) != 0U)) ? 1U : 0U;
        }
        else
        {
            /* per_ck off */
        }
    }
    else
    {
        /* pll2_p / pll3_r: not configured by the SPL */
    }
    return ok;
}

/* LDORDY gate: revisions with LDORDY must see it; revision X (0x2001) has no known LDORDY (HW-183) */
static SPL_Status Adc_LdoGate(const ADC_TypeDef *a)
{
    uint16_t rev = 0U;
    SPL_Status st = DBGMCU_GetRevision(&rev);

    if (st != SPL_OK)
    {
        return st;
    }
    if ((rev != ADC_REV_X) && ((a->ISR & ADC_ISR_LDORDY) == 0U))
    {
        return SPL_ERR_STATE;
    }
    return SPL_OK;
}

/* powered with a ready clock: DEEPPWD = 0, ADVREGEN = 1, clock valid, LDORDY */
static SPL_Status Adc_Powered(const ADC_TypeDef *a)
{
    uint32_t cr = a->CR;

    if (((cr & ADC_CR_DEEPPWD) != 0U) || ((cr & ADC_CR_ADVREGEN) == 0U) || (Adc_ClockValid(a) == 0U))
    {
        return SPL_ERR_STATE;
    }
    return Adc_LdoGate(a);
}

/* one CR store: rw bits as given (masked), one command */
static void Adc_CrStore(ADC_TypeDef *a, uint32_t rw, uint32_t cmd)
{
    a->CR = (rw & ADC_CR_RW_MASK) | cmd;
}

/* ---- resolution tables ---- */

static uint32_t Adc_ResBitsOfCode(uint32_t cfgr)
{
    uint32_t code = (cfgr & ADC_CFGR_RES_Msk) >> ADC_CFGR_RES_Pos;
    uint32_t bits = 16U;

    if ((code == 1U) || (code == 5U))
    {
        bits = 14U;
    }
    else if ((code == 2U) || (code == 6U))
    {
        bits = 12U;
    }
    else if (code == 3U)
    {
        bits = 10U;
    }
    else if (code == 7U)
    {
        bits = 8U;
    }
    else
    {
        /* 000 = 16 bit; 100 is reserved on revision V (read as 16) */
    }
    return bits;
}

/* low threshold / offset bits that must be zero below 16 bit resolution */
static uint32_t Adc_LowMask(uint32_t bits)
{
    return (1U << (16U - bits)) - 1U;
}

static uint32_t Adc_Log2Ceil(uint32_t ratio)
{
    uint32_t l = 0U;

    while ((1U << l) < ratio)
    {
        l++;
    }
    return l;
}

/* result width of the oversampled data: resolution + ceil(log2 ratio) - right_shift + left_shift (derived rule) */
static uint32_t Adc_OvsWidth(uint32_t bits, uint32_t ratio, uint32_t rshift, uint32_t lshift)
{
    uint32_t sum = bits + Adc_Log2Ceil(ratio) + lshift;

    return (sum > rshift) ? (sum - rshift) : 0U;
}

static uint32_t Adc_OvsWidthOfRegs(const ADC_TypeDef *a, uint32_t bits)
{
    uint32_t cfgr2 = a->CFGR2;

    return Adc_OvsWidth(bits, ((cfgr2 & ADC_CFGR2_OVSR_Msk) >> ADC_CFGR2_OVSR_Pos) + 1U,
                        (cfgr2 & ADC_CFGR2_OVSS_Msk) >> ADC_CFGR2_OVSS_Pos,
                        (cfgr2 & ADC_CFGR2_LSHIFT_Msk) >> ADC_CFGR2_LSHIFT_Pos);
}

/* threshold low bits for the current mode: oversampling compares the 26 bit sum (no rule) */
static uint32_t Adc_ThrBad(const ADC_TypeDef *a, uint32_t bits, uint32_t v)
{
    return (((a->CFGR2 & ADC_CFGR2_ROVSE) == 0U) && ((v & Adc_LowMask(bits)) != 0U)) ? 1U : 0U;
}

/* 1 when a resolution of `bits` conflicts with a watchdog threshold, an offset or the oversampling in use */
static uint32_t Adc_ResConflict(const ADC_TypeDef *a, uint32_t bits)
{
    uint32_t bad = 0U;
    uint32_t i;
    const volatile uint32_t *ofr[4];

    ofr[0] = &a->OFR1;
    ofr[1] = &a->OFR2;
    ofr[2] = &a->OFR3;
    ofr[3] = &a->OFR4;
    if (((a->CFGR & ADC_CFGR_AWD1EN) != 0U) &&
        ((Adc_ThrBad(a, bits, a->LTR1) != 0U) || (Adc_ThrBad(a, bits, a->HTR1) != 0U)))
    {
        bad = 1U;
    }
    if (((a->AWD2CR & ADC_AWD2CR_AWD2CH_Msk) != 0U) &&
        ((Adc_ThrBad(a, bits, a->LTR2) != 0U) || (Adc_ThrBad(a, bits, a->HTR2) != 0U)))
    {
        bad = 1U;
    }
    if (((a->AWD3CR & ADC_AWD3CR_AWD3CH_Msk) != 0U) &&
        ((Adc_ThrBad(a, bits, a->LTR3) != 0U) || (Adc_ThrBad(a, bits, a->HTR3) != 0U)))
    {
        bad = 1U;
    }
    for (i = 0U; i < 4U; i++)
    {
        if ((*ofr[i] & Adc_LowMask(bits)) != 0U)
        {
            bad = 1U;
        }
    }
    if (((a->CFGR2 & ADC_CFGR2_ROVSE) != 0U) && (Adc_OvsWidthOfRegs(a, bits) > 32U))
    {
        bad = 1U;
    }
    return bad;
}

/* ---- power ---- */

SPL_Status ADC_PowerRegulator(ADC_TypeDef *adc)
{
    SPL_Status st;
    uint32_t rw;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    st = Adc_Idle(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    rw = adc->CR & ADC_CR_RW_MASK;
    if ((rw & (ADC_CR_DEEPPWD | ADC_CR_ADVREGEN)) == ADC_CR_ADVREGEN)
    {
        return SPL_OK; /* already powered */
    }
    rw &= ~ADC_CR_DEEPPWD;
    Adc_CrStore(adc, rw, 0U);
    rw |= ADC_CR_ADVREGEN;
    Adc_CrStore(adc, rw, 0U);
    return SPL_OK;
}

SPL_Status ADC_RegulatorReady(ADC_TypeDef *adc, uint32_t *ready)
{
    uint16_t rev = 0U;
    SPL_Status st;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(ready != NULL, SPL_ERR_PARAM);
    st = DBGMCU_GetRevision(&rev);
    if (st != SPL_OK)
    {
        return st;
    }
    if (rev == ADC_REV_X)
    {
        return SPL_ERR_UNSUPPORTED;
    }
    *ready = ((adc->ISR & ADC_ISR_LDORDY) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status ADC_PowerDown(ADC_TypeDef *adc, uint32_t deep)
{
    SPL_Status st;
    uint32_t rw;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(deep <= 1U, SPL_ERR_PARAM);
    st = Adc_Idle(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    rw = (adc->CR & ADC_CR_RW_MASK) & ~ADC_CR_ADVREGEN;
    if (deep != 0U)
    {
        rw |= ADC_CR_DEEPPWD;
    }
    Adc_CrStore(adc, rw, 0U);
    return SPL_OK;
}

/* ---- calibration ---- */

SPL_Status ADC_StartCalibration(ADC_TypeDef *adc, uint32_t mode, uint32_t linearity)
{
    SPL_Status st;
    uint32_t rw;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((mode <= ADC_CAL_DIFF) && (linearity <= 1U), SPL_ERR_PARAM);
    st = Adc_Idle(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    st = Adc_Powered(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    rw = (adc->CR & ADC_CR_RW_MASK) & ~(ADC_CR_ADCALDIF | ADC_CR_ADCALLIN);
    rw |= (mode != 0U) ? ADC_CR_ADCALDIF : 0U;
    rw |= (linearity != 0U) ? ADC_CR_ADCALLIN : 0U;
    Adc_CrStore(adc, rw, 0U); /* ADCALDIF and ADCALLIN first, then ADCAL */
    Adc_CrStore(adc, rw, ADC_CR_ADCAL);
    return SPL_OK;
}

SPL_Status ADC_CalibrationDone(ADC_TypeDef *adc, uint32_t *done)
{
    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(done != NULL, SPL_ERR_PARAM);
    *done = ((adc->CR & ADC_CR_ADCAL) == 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status ADC_GetCalibrationFactors(ADC_TypeDef *adc, uint32_t *single, uint32_t *diff)
{
    uint32_t v;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((single != NULL) && (diff != NULL), SPL_ERR_PARAM);
    if ((adc->CR & ADC_CR_ADCAL) != 0U)
    {
        return SPL_BUSY;
    }
    v = adc->CALFACT;
    *single = (v & ADC_CALFACT_CALFACT_S_Msk) >> ADC_CALFACT_CALFACT_S_Pos;
    *diff = (v & ADC_CALFACT_CALFACT_D_Msk) >> ADC_CALFACT_CALFACT_D_Pos;
    return SPL_OK;
}

/* CALFACT / CALFACT2 / LINCALRDYW writes: ADEN = 1, ADDIS = 0, ADSTART = 0 */
static SPL_Status Adc_EnabledIdle(const ADC_TypeDef *a)
{
    uint32_t cr = a->CR;

    if ((cr & (ADC_CR_ADDIS | ADC_CR_ADCAL)) != 0U)
    {
        return SPL_BUSY;
    }
    if ((cr & ADC_CR_ADEN) == 0U)
    {
        return SPL_ERR_STATE;
    }
    return Adc_NoConv(a);
}

SPL_Status ADC_SetCalibrationFactors(ADC_TypeDef *adc, uint32_t single, uint32_t diff)
{
    SPL_Status st;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((single <= 0x7FFU) && (diff <= 0x7FFU), SPL_ERR_PARAM);
    st = Adc_EnabledIdle(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    adc->CALFACT = (single << ADC_CALFACT_CALFACT_S_Pos) | (diff << ADC_CALFACT_CALFACT_D_Pos);
    return SPL_OK;
}

/* linearity words: bit LINCALRDYWw = 1 << (21 + w), w = 1..6 */
static uint32_t Adc_LinBit(uint32_t word)
{
    return 1U << (21U + word);
}

static SPL_Status Adc_LinReady(const ADC_TypeDef *a)
{
    SPL_Status st = Adc_EnabledIdle(a);

    if (st != SPL_OK)
    {
        return st;
    }
    return ((a->ISR & ADC_ISR_ADRDY) == 0U) ? SPL_ERR_STATE : SPL_OK;
}

SPL_Status ADC_LinearityReadBegin(ADC_TypeDef *adc, uint32_t word)
{
    SPL_Status st;
    uint32_t cr;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((word >= 1U) && (word <= 6U), SPL_ERR_PARAM);
    st = Adc_LinReady(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    cr = adc->CR;
    if ((cr & Adc_LinBit(word)) == 0U)
    {
        return SPL_ERR_STATE; /* no linearity calibration, or already begun */
    }
    Adc_CrStore(adc, (cr & ADC_CR_RW_MASK) & ~Adc_LinBit(word), 0U); /* one LINCALRDYWx bit only */
    return SPL_OK;
}

SPL_Status ADC_LinearityReadWord(ADC_TypeDef *adc, uint32_t word, uint32_t *value, uint32_t *ready)
{
    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((word >= 1U) && (word <= 6U), SPL_ERR_PARAM);
    SPL_REQUIRE((value != NULL) && (ready != NULL), SPL_ERR_PARAM);
    *ready = ((adc->CR & Adc_LinBit(word)) == 0U) ? 1U : 0U;
    if (*ready != 0U)
    {
        *value = adc->CALFACT2 & ((word == 6U) ? 0x3FFU : ADC_CALFACT2_LINCALFACT_Msk);
    }
    return SPL_OK;
}

SPL_Status ADC_LinearityWriteWord(ADC_TypeDef *adc, uint32_t word, uint32_t value)
{
    SPL_Status st;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((word >= 1U) && (word <= 6U), SPL_ERR_PARAM);
    SPL_REQUIRE(value <= ((word == 6U) ? 0x3FFU : ADC_CALFACT2_LINCALFACT_Msk), SPL_ERR_PARAM);
    st = Adc_LinReady(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    adc->CALFACT2 = value;
    Adc_CrStore(adc, (adc->CR & ADC_CR_RW_MASK) | Adc_LinBit(word), 0U);
    return SPL_OK;
}

SPL_Status ADC_LinearityWordDone(ADC_TypeDef *adc, uint32_t word, uint32_t *done)
{
    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((word >= 1U) && (word <= 6U), SPL_ERR_PARAM);
    SPL_REQUIRE(done != NULL, SPL_ERR_PARAM);
    *done = ((adc->CR & Adc_LinBit(word)) != 0U) ? 1U : 0U;
    return SPL_OK;
}

/* ---- enable / disable ---- */

SPL_Status ADC_Enable(ADC_TypeDef *adc)
{
    uint32_t cr;
    SPL_Status st;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    cr = adc->CR;
    if ((cr & ADC_CR_PENDING) != 0U)
    {
        return SPL_BUSY;
    }
    if ((cr & ADC_CR_ADEN) != 0U)
    {
        return SPL_OK; /* already enabled */
    }
    st = Adc_Powered(adc); /* DEEPPWD, ADVREGEN, clock, LDORDY */
    if (st != SPL_OK)
    {
        return st;
    }
    adc->ISR = ADC_ISR_ADRDY; /* rc_w1: clear before ADEN */
    Adc_CrStore(adc, cr, ADC_CR_ADEN);
    return SPL_OK;
}

SPL_Status ADC_Ready(ADC_TypeDef *adc, uint32_t *ready)
{
    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(ready != NULL, SPL_ERR_PARAM);
    *ready = ((adc->ISR & ADC_ISR_ADRDY) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status ADC_Disable(ADC_TypeDef *adc)
{
    uint32_t cr;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    cr = adc->CR;
    if ((cr & ADC_CR_ADDIS) != 0U)
    {
        return SPL_OK; /* already requested */
    }
    if ((cr & (ADC_CR_ADSTP | ADC_CR_JADSTP | ADC_CR_ADCAL)) != 0U)
    {
        return SPL_BUSY;
    }
    if ((cr & (ADC_CR_ADSTART | ADC_CR_JADSTART)) != 0U)
    {
        return SPL_ERR_STATE; /* ADC_StopRegular first */
    }
    if ((cr & ADC_CR_ADEN) == 0U)
    {
        return SPL_OK;
    }
    Adc_CrStore(adc, cr, ADC_CR_ADDIS);
    return SPL_OK;
}

SPL_Status ADC_Disabled(ADC_TypeDef *adc, uint32_t *disabled)
{
    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(disabled != NULL, SPL_ERR_PARAM);
    *disabled = ((adc->CR & (ADC_CR_ADEN | ADC_CR_ADDIS)) == 0U) ? 1U : 0U;
    return SPL_OK;
}

/* ---- common block ---- */

/* every ADC of the block Idle (a pending command anywhere: BUSY only if nothing is STATE) */
static SPL_Status Adc_BlockIdle(const ADC_TypeDef *adc)
{
    const ADC_TypeDef *list[2];
    uint32_t n = (adc == ADC3) ? 1U : 2U;
    uint32_t i;
    uint32_t busy = 0U;
    uint32_t state = 0U;

    list[0] = (adc == ADC3) ? ADC3 : ADC1;
    list[1] = ADC2;
    for (i = 0U; i < n; i++)
    {
        SPL_Status st = Adc_Idle(list[i]);

        busy |= (st == SPL_BUSY) ? 1U : 0U;
        state |= (st == SPL_ERR_STATE) ? 1U : 0U;
    }
    if (((adc->CR & ADC_CR_DEEPPWD) != 0U) || (state != 0U))
    {
        return SPL_ERR_STATE;
    }
    return (busy != 0U) ? SPL_BUSY : SPL_OK;
}

SPL_Status ADC_CommonClockConfig(ADC_TypeDef *adc, uint32_t ckmode, uint32_t presc, uint32_t analog_hz)
{
    SPL_Status st;
    uint32_t code;
    uint32_t n;
    uint32_t i;
    ADC_TypeDef *list[2];
    ADC_Common_TypeDef *common;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((ckmode <= ADC_CLOCK_SYNC_DIV4) && (presc <= 11U), SPL_ERR_PARAM);
    SPL_REQUIRE((ckmode == ADC_CLOCK_ASYNC) || (presc == 0U), SPL_ERR_PARAM);
    code = ADC_BoostCode(analog_hz);
    SPL_REQUIRE(code != ADC_NONE, SPL_ERR_PARAM);
    st = Adc_BlockIdle(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    common = Adc_Common(adc);
    common->CCR = (common->CCR & ~(ADC_CCR_CKMODE_Msk | ADC_CCR_PRESC_Msk)) | (ckmode << ADC_CCR_CKMODE_Pos) |
                  (presc << ADC_CCR_PRESC_Pos);
    n = (adc == ADC3) ? 1U : 2U;
    list[0] = (adc == ADC3) ? ADC3 : ADC1;
    list[1] = ADC2;
    for (i = 0U; i < n; i++)
    {
        uint32_t cr = list[i]->CR;

        if ((cr & ADC_CR_DEEPPWD) == 0U) /* an ADC in deep power-down gets its BOOST when it is configured */
        {
            Adc_CrStore(list[i], (cr & ~ADC_CR_BOOST_Msk) | (code << ADC_CR_BOOST_Pos), 0U);
            if (((list[i]->CR & ADC_CR_BOOST_Msk) >> ADC_CR_BOOST_Pos) != code)
            {
                return SPL_ERR_HW;
            }
        }
    }
    return SPL_OK;
}

SPL_Status ADC_InternalChannelsConfig(ADC_TypeDef *adc, uint32_t mask)
{
    SPL_Status st;
    uint32_t ccr;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((mask & ~(ADC_INTERNAL_VBAT | ADC_INTERNAL_TSEN | ADC_INTERNAL_VREFINT)) == 0U, SPL_ERR_PARAM);
    if (adc != ADC3)
    {
        return SPL_ERR_UNSUPPORTED; /* HW-185 */
    }
    st = Adc_BlockIdle(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    ccr = ADC3_COMMON->CCR & ~(ADC_CCR_VBATEN | ADC_CCR_TSEN | ADC_CCR_VREFEN);
    ccr |= ((mask & ADC_INTERNAL_VBAT) != 0U) ? ADC_CCR_VBATEN : 0U;
    ccr |= ((mask & ADC_INTERNAL_TSEN) != 0U) ? ADC_CCR_TSEN : 0U;
    ccr |= ((mask & ADC_INTERNAL_VREFINT) != 0U) ? ADC_CCR_VREFEN : 0U;
    ADC3_COMMON->CCR = ccr;
    return SPL_OK;
}

/* ---- regular group ---- */

SPL_Status ADC_RegularConfig(ADC_TypeDef *adc, const ADC_RegularConfigTypeDef *cfg)
{
    SPL_Status st;
    uint32_t res;
    uint32_t cfgr;
    static const uint8_t res_bits[5] = {16U, 14U, 12U, 10U, 8U};

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->resolution <= ADC_RES_8BIT) && (cfg->power <= 1U), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->power == 0U) || (cfg->resolution == ADC_RES_14BIT) || (cfg->resolution == ADC_RES_12BIT),
                SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->continuous <= 1U) && (cfg->overrun_overwrite <= 1U) && (cfg->autodelay <= 1U),
                SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->disc_count <= 8U) && (cfg->ext_edge <= ADC_EDGE_BOTH) && (cfg->ext_sel <= 31U) &&
                    (cfg->dma <= ADC_DMA_CIRCULAR),
                SPL_ERR_PARAM);
    SPL_REQUIRE(!((cfg->continuous != 0U) && (cfg->disc_count != 0U)), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->ext_edge != ADC_EDGE_SOFTWARE) || (cfg->ext_sel == 0U), SPL_ERR_PARAM);
    st = Adc_NoConv(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    if (((adc->CFGR2 & ADC_CFGR2_TROVS) != 0U) &&
        ((cfg->continuous != 0U) || (cfg->ext_edge == ADC_EDGE_SOFTWARE)))
    {
        return SPL_ERR_STATE; /* TROVS needs a trigger for every conversion */
    }
    if (Adc_ResConflict(adc, res_bits[cfg->resolution]) != 0U)
    {
        return SPL_ERR_STATE;
    }
    switch (cfg->resolution)
    {
    case ADC_RES_14BIT:
        res = (cfg->power != 0U) ? 5U : 1U;
        break;
    case ADC_RES_12BIT:
        res = (cfg->power != 0U) ? 6U : 2U;
        break;
    case ADC_RES_10BIT:
        res = 3U;
        break;
    case ADC_RES_8BIT:
        res = 7U;
        break;
    default:
        res = 0U;
        break;
    }
    cfgr = adc->CFGR & ~(ADC_CFGR_RES_Msk | ADC_CFGR_DMNGT_Msk | ADC_CFGR_EXTSEL_Msk | ADC_CFGR_EXTEN_Msk |
                         ADC_CFGR_OVRMOD | ADC_CFGR_CONT | ADC_CFGR_DISCEN | ADC_CFGR_DISCNUM_Msk |
                         ADC_CFGR_AUTDLY);
    cfgr |= (res << ADC_CFGR_RES_Pos);
    cfgr |= (cfg->dma == ADC_DMA_CIRCULAR) ? 3U : (uint32_t)cfg->dma; /* DMNGT: 0, 1, 3 */
    cfgr |= ((uint32_t)cfg->ext_sel << ADC_CFGR_EXTSEL_Pos) | ((uint32_t)cfg->ext_edge << ADC_CFGR_EXTEN_Pos);
    cfgr |= (cfg->overrun_overwrite != 0U) ? ADC_CFGR_OVRMOD : 0U;
    cfgr |= (cfg->continuous != 0U) ? ADC_CFGR_CONT : 0U;
    cfgr |= (cfg->autodelay != 0U) ? ADC_CFGR_AUTDLY : 0U;
    if (cfg->disc_count != 0U)
    {
        cfgr |= ADC_CFGR_DISCEN | (((uint32_t)cfg->disc_count - 1U) << ADC_CFGR_DISCNUM_Pos);
    }
    adc->CFGR = cfgr;
    return SPL_OK;
}

/* PCSEL bits a channel needs: its own and, when differential, the pad of its negative input */
static uint32_t Adc_PcselOf(const ADC_TypeDef *a, uint32_t ch)
{
    uint32_t need = 1U << ch;
    uint32_t k = ADC_DiffNegChannel(a, ch);

    if (((a->DIFSEL & need) != 0U) && (k != ADC_NONE))
    {
        need |= 1U << k;
    }
    return need;
}

/* internal channel of ADC3 selected without its CCR enable bit */
static uint32_t Adc_InternalOff(const ADC_TypeDef *a, uint32_t ch)
{
    uint32_t ccr = ADC3_COMMON->CCR;

    if (a != ADC3)
    {
        return 0U;
    }
    return (((ch == 17U) && ((ccr & ADC_CCR_VBATEN) == 0U)) || ((ch == 18U) && ((ccr & ADC_CCR_TSEN) == 0U)) ||
            ((ch == 19U) && ((ccr & ADC_CCR_VREFEN) == 0U)))
               ? 1U
               : 0U;
}

SPL_Status ADC_RegularSequenceConfig(ADC_TypeDef *adc, const uint8_t *channels, uint32_t length)
{
    SPL_Status st;
    uint32_t i;
    uint32_t pcsel = 0U;
    uint32_t sqr[4] = {0U, 0U, 0U, 0U};

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((channels != NULL) && (length >= 1U) && (length <= 16U), SPL_ERR_PARAM);
    for (i = 0U; i < length; i++)
    {
        SPL_REQUIRE(channels[i] <= ADC_CH_MAX, SPL_ERR_PARAM);
    }
    st = Adc_NoConv(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    for (i = 0U; i < length; i++)
    {
        uint32_t ch = channels[i];
        uint32_t reg;
        uint32_t pos = (i < 4U) ? (6U + (6U * i)) : ((i < 9U) ? (6U * (i - 4U)) : ((i < 14U) ? (6U * (i - 9U)) : (6U * (i - 14U))));

        if (i < 4U)
        {
            reg = 0U;
        }
        else if (i < 9U)
        {
            reg = 1U;
        }
        else if (i < 14U)
        {
            reg = 2U;
        }
        else
        {
            reg = 3U;
        }

        if (Adc_InternalOff(adc, ch) != 0U)
        {
            return SPL_ERR_STATE; /* the CCR enable bit of an internal channel is clear */
        }
        pcsel |= Adc_PcselOf(adc, ch);
        sqr[reg] |= ch << pos;
    }
    sqr[0] |= length - 1U;
    adc->PCSEL = pcsel; /* before SQR */
    adc->SQR1 = sqr[0];
    adc->SQR2 = sqr[1];
    adc->SQR3 = sqr[2];
    adc->SQR4 = sqr[3];
    return SPL_OK;
}

SPL_Status ADC_SetSamplingTime(ADC_TypeDef *adc, uint32_t channel, uint32_t code)
{
    SPL_Status st;
    volatile uint32_t *reg;
    uint32_t pos;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((channel <= ADC_CH_MAX) && (code <= 7U), SPL_ERR_PARAM);
    st = Adc_NoConv(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    reg = (channel < 10U) ? &adc->SMPR1 : &adc->SMPR2;
    pos = 3U * ((channel < 10U) ? channel : (channel - 10U));
    *reg = (*reg & ~(7UL << pos)) | (code << pos);
    return SPL_OK;
}

SPL_Status ADC_SetDifferentialChannels(ADC_TypeDef *adc, uint32_t mask)
{
    SPL_Status st;
    uint32_t ch;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(mask <= ADC_DIFSEL_DIFSEL_Msk, SPL_ERR_PARAM);
    for (ch = 0U; ch <= ADC_CH_MAX; ch++)
    {
        SPL_REQUIRE(((mask & (1U << ch)) == 0U) || (ADC_DiffNegChannel(adc, ch) != ADC_NONE), SPL_ERR_PARAM);
    }
    st = Adc_Idle(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    adc->DIFSEL = mask;
    return SPL_OK;
}

/* ---- oversampling, offset, watchdogs ---- */

SPL_Status ADC_OversamplingConfig(ADC_TypeDef *adc, const ADC_OversamplingTypeDef *cfg)
{
    SPL_Status st;
    uint32_t cfgr2;
    uint32_t bits;
    uint32_t i;
    const volatile uint32_t *ofr[4];

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->enable <= 1U) && (cfg->resumed <= 1U) && (cfg->triggered <= 1U), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->right_shift <= 11U) && (cfg->left_shift <= 15U), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->enable == 0U) || ((cfg->ratio >= 2U) && (cfg->ratio <= 1024U)), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->triggered == 0U) || (cfg->resumed != 0U), SPL_ERR_PARAM); /* RM Table 220 */
    st = Adc_NoConv(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    bits = Adc_ResBitsOfCode(adc->CFGR);
    if ((cfg->enable != 0U) && (Adc_OvsWidth(bits, cfg->ratio, cfg->right_shift, cfg->left_shift) > 32U))
    {
        return SPL_ERR_STATE; /* the result width depends on the resolution in CFGR */
    }
    if ((cfg->enable != 0U) && (cfg->triggered != 0U) &&
        (((adc->CFGR & ADC_CFGR_CONT) != 0U) || ((adc->CFGR & ADC_CFGR_EXTEN_Msk) == 0U)))
    {
        return SPL_ERR_STATE; /* TROVS: every conversion needs a trigger */
    }
    ofr[0] = &adc->OFR1;
    ofr[1] = &adc->OFR2;
    ofr[2] = &adc->OFR3;
    ofr[3] = &adc->OFR4;
    for (i = 0U; (cfg->enable != 0U) && (i < 4U); i++)
    {
        if ((*ofr[i] & ADC_OFR1_SSATE) != 0U)
        {
            return SPL_ERR_STATE; /* SSATE is not supported with oversampling */
        }
    }
    if ((cfg->enable != 0U) && ((adc->CFGR2 & (ADC_CFGR2_RSHIFT1 | ADC_CFGR2_RSHIFT2 | ADC_CFGR2_RSHIFT3 |
                                               ADC_CFGR2_RSHIFT4)) != 0U))
    {
        return SPL_ERR_STATE; /* RSHIFT is not supported with oversampling */
    }
    cfgr2 = adc->CFGR2 & ~(ADC_CFGR2_ROVSE | ADC_CFGR2_OVSR_Msk | ADC_CFGR2_OVSS_Msk | ADC_CFGR2_TROVS |
                           ADC_CFGR2_ROVSM | ADC_CFGR2_LSHIFT_Msk);
    cfgr2 |= ((uint32_t)cfg->left_shift << ADC_CFGR2_LSHIFT_Pos);
    if (cfg->enable != 0U)
    {
        cfgr2 |= ADC_CFGR2_ROVSE | (((uint32_t)cfg->ratio - 1U) << ADC_CFGR2_OVSR_Pos) |
                 ((uint32_t)cfg->right_shift << ADC_CFGR2_OVSS_Pos);
        cfgr2 |= (cfg->resumed != 0U) ? ADC_CFGR2_ROVSM : 0U;
        cfgr2 |= (cfg->triggered != 0U) ? ADC_CFGR2_TROVS : 0U;
    }
    adc->CFGR2 = cfgr2;
    return SPL_OK;
}

SPL_Status ADC_OffsetConfig(ADC_TypeDef *adc, uint32_t index, const ADC_OffsetTypeDef *cfg)
{
    SPL_Status st;
    volatile uint32_t *ofr[4];
    uint32_t bits;
    uint32_t i;
    uint32_t rshift_bit;
    uint32_t value;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((index >= 1U) && (index <= 4U) && (cfg != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->channel <= ADC_CH_MAX) && (cfg->signed_sat <= 1U) && (cfg->rshift <= 1U), SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->offset <= ADC_OFR1_OFFSET1_Msk, SPL_ERR_PARAM);
    SPL_REQUIRE(!((cfg->signed_sat != 0U) && (cfg->rshift != 0U)), SPL_ERR_PARAM);
    st = Adc_NoConv(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    bits = Adc_ResBitsOfCode(adc->CFGR);
    if (((cfg->signed_sat != 0U) || (cfg->rshift != 0U)) &&
        ((bits != 16U) && (bits != 8U)))
    {
        return SPL_ERR_STATE; /* SSATE and RSHIFT: 16 and 8 bit formats only */
    }
    if (((cfg->signed_sat != 0U) || (cfg->rshift != 0U)) && ((adc->CFGR2 & ADC_CFGR2_ROVSE) != 0U))
    {
        return SPL_ERR_STATE; /* not supported with oversampling */
    }
    if ((cfg->offset & Adc_LowMask(bits)) != 0U)
    {
        return SPL_ERR_STATE; /* low bits below the resolution must be 0 */
    }
    if (((adc->CFGR2 & ADC_CFGR2_ROVSE) == 0U) && (cfg->offset > 0xFFFFU))
    {
        return SPL_ERR_STATE; /* the offset must stay below the full-scale value */
    }
    ofr[0] = &adc->OFR1;
    ofr[1] = &adc->OFR2;
    ofr[2] = &adc->OFR3;
    ofr[3] = &adc->OFR4;
    for (i = 0U; i < 4U; i++)
    {
        uint32_t v = *ofr[i];

        if ((i != (index - 1U)) && ((v & ADC_OFR1_OFFSET1_Msk) != 0U) &&
            (((v >> ADC_OFR1_OFFSET1_CH_Pos) & 0x1FU) == cfg->channel))
        {
            return SPL_ERR_STATE; /* two offsets on one channel: not described by the RM */
        }
    }
    value = (cfg->offset << ADC_OFR1_OFFSET1_Pos) | ((uint32_t)cfg->channel << ADC_OFR1_OFFSET1_CH_Pos) |
            ((cfg->signed_sat != 0U) ? ADC_OFR1_SSATE : 0U);
    *ofr[index - 1U] = value;
    rshift_bit = (uint32_t)(ADC_CFGR2_RSHIFT1 << (index - 1U));
    adc->CFGR2 = (adc->CFGR2 & ~rshift_bit) | ((cfg->rshift != 0U) ? rshift_bit : 0U);
    return SPL_OK;
}

SPL_Status ADC_Awd1Config(ADC_TypeDef *adc, const ADC_Awd1TypeDef *cfg)
{
    SPL_Status st;
    uint32_t bits;
    uint32_t cfgr;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->enable <= 1U) && (cfg->single <= 1U) && (cfg->channel <= ADC_CH_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->high <= ADC_THR_MAX) && (cfg->low <= cfg->high), SPL_ERR_PARAM);
    st = Adc_NoConv(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    bits = Adc_ResBitsOfCode(adc->CFGR);
    if ((Adc_ThrBad(adc, bits, cfg->low) != 0U) || (Adc_ThrBad(adc, bits, cfg->high) != 0U))
    {
        return SPL_ERR_STATE;
    }
    adc->LTR1 = cfg->low;
    adc->HTR1 = cfg->high;
    cfgr = adc->CFGR & ~(ADC_CFGR_AWD1EN | ADC_CFGR_AWD1SGL | ADC_CFGR_AWD1CH_Msk);
    cfgr |= (cfg->enable != 0U) ? ADC_CFGR_AWD1EN : 0U;
    cfgr |= (cfg->single != 0U) ? ADC_CFGR_AWD1SGL : 0U;
    cfgr |= ((uint32_t)cfg->channel << ADC_CFGR_AWD1CH_Pos);
    adc->CFGR = cfgr;
    return SPL_OK;
}

SPL_Status ADC_Awd23Config(ADC_TypeDef *adc, uint32_t which, uint32_t channel_mask, uint32_t low, uint32_t high)
{
    SPL_Status st;
    uint32_t bits;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((which == 2U) || (which == 3U), SPL_ERR_PARAM);
    SPL_REQUIRE(channel_mask <= ADC_AWD2CR_AWD2CH_Msk, SPL_ERR_PARAM);
    SPL_REQUIRE((high <= ADC_THR_MAX) && (low <= high), SPL_ERR_PARAM);
    st = Adc_NoConv(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    bits = Adc_ResBitsOfCode(adc->CFGR);
    if ((Adc_ThrBad(adc, bits, low) != 0U) || (Adc_ThrBad(adc, bits, high) != 0U))
    {
        return SPL_ERR_STATE;
    }
    if (which == 2U)
    {
        adc->LTR2 = low;
        adc->HTR2 = high;
        adc->AWD2CR = channel_mask;
    }
    else
    {
        adc->LTR3 = low;
        adc->HTR3 = high;
        adc->AWD3CR = channel_mask;
    }
    return SPL_OK;
}

/* ---- start, read, stop, flags ---- */

/* 1 when PCSEL covers every channel of the sequence (and differential partners) and no internal channel lacks its
 * CCR bit */
static uint32_t Adc_SeqReady(const ADC_TypeDef *a)
{
    uint32_t len = (a->SQR1 & ADC_SQR1_L) + 1U;
    uint32_t i;

    for (i = 0U; i < len; i++)
    {
        uint32_t reg;
        uint32_t pos;
        uint32_t ch;
        uint32_t need;

        if (i < 4U)
        {
            reg = a->SQR1;
            pos = 6U + (6U * i);
        }
        else if (i < 9U)
        {
            reg = a->SQR2;
            pos = 6U * (i - 4U);
        }
        else if (i < 14U)
        {
            reg = a->SQR3;
            pos = 6U * (i - 9U);
        }
        else
        {
            reg = a->SQR4;
            pos = 6U * (i - 14U);
        }
        ch = (reg >> pos) & 0x1FU;
        need = Adc_PcselOf(a, ch);
        if (((a->PCSEL & need) != need) || (Adc_InternalOff(a, ch) != 0U))
        {
            return 0U;
        }
    }
    return 1U;
}

SPL_Status ADC_Start(ADC_TypeDef *adc)
{
    uint32_t cr;
    uint32_t cfgr;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    cr = adc->CR;
    cfgr = adc->CFGR;
    if ((cr & ADC_CR_PENDING) != 0U)
    {
        return SPL_BUSY;
    }
    if (((cr & ADC_CR_ADEN) == 0U) || ((adc->ISR & ADC_ISR_ADRDY) == 0U) || (Adc_Foreign(adc) != 0U))
    {
        return SPL_ERR_STATE;
    }
    if ((cr & ADC_CR_ADSTART) != 0U)
    {
        return (((cfgr & ADC_CFGR_CONT) == 0U) && ((cfgr & ADC_CFGR_EXTEN_Msk) == 0U)) ? SPL_BUSY : SPL_ERR_STATE;
    }
    if (((adc->ISR & ADC_ISR_OVR) != 0U) && ((cfgr & ADC_CFGR_OVRMOD) == 0U))
    {
        return SPL_ERR_HW; /* ADC_ClearErrors first */
    }
    if (Adc_SeqReady(adc) == 0U)
    {
        return SPL_ERR_STATE;
    }
    adc->ISR = ADC_ISR_EOC | ADC_ISR_EOS;
    Adc_CrStore(adc, cr, ADC_CR_ADSTART);
    return SPL_OK;
}

SPL_Status ADC_TryRead(ADC_TypeDef *adc, uint32_t *value)
{
    uint32_t cr;
    uint32_t cfgr;
    uint32_t isr;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    cr = adc->CR;
    cfgr = adc->CFGR;
    isr = adc->ISR;
    if ((cfgr & ADC_CFGR_DMNGT_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* a CPU read would steal the DMA sample */
    }
    if (((isr & ADC_ISR_OVR) != 0U) && ((cfgr & ADC_CFGR_OVRMOD) == 0U))
    {
        return SPL_ERR_HW;
    }
    if ((isr & ADC_ISR_EOC) == 0U)
    {
        if ((cr & ADC_CR_ADSTART) != 0U)
        {
            return SPL_WOULD_BLOCK;
        }
        if ((adc->ISR & ADC_ISR_EOC) == 0U) /* ADEN = 0 or nothing started: STATE; EOS clears ADSTART right after the last EOC: look again */
        {
            return SPL_ERR_STATE;
        }
    }
    *value = adc->DR; /* one read: it clears EOC */
    return SPL_OK;
}

SPL_Status ADC_StopRegular(ADC_TypeDef *adc)
{
    uint32_t cr;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    cr = adc->CR;
    if ((cr & ADC_CR_ADSTP) != 0U)
    {
        return SPL_OK; /* pending */
    }
    if ((cr & ADC_CR_ADDIS) != 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((cr & ADC_CR_ADSTART) == 0U)
    {
        return SPL_OK; /* nothing to stop (ADSTP with ADSTART = 0 is forbidden) */
    }
    Adc_CrStore(adc, cr, ADC_CR_ADSTP);
    return SPL_OK;
}

SPL_Status ADC_RegularStopped(ADC_TypeDef *adc, uint32_t *stopped)
{
    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(stopped != NULL, SPL_ERR_PARAM);
    *stopped = ((adc->CR & (ADC_CR_ADSTART | ADC_CR_ADSTP)) == 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status ADC_GetFlags(ADC_TypeDef *adc, uint32_t *flags)
{
    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = adc->ISR & ADC_FLAGS_READ;
    return SPL_OK;
}

SPL_Status ADC_ClearFlags(ADC_TypeDef *adc, uint32_t mask)
{
    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((mask != 0U) && ((mask & ~ADC_FLAGS_CLEARABLE) == 0U), SPL_ERR_PARAM);
    adc->ISR = mask;
    (void)adc->ISR; /* METHOD 1.7: the clear has reached the peripheral before return */
    return SPL_OK;
}

SPL_Status ADC_ClearErrors(ADC_TypeDef *adc)
{
    return ADC_ClearFlags(adc, ADC_FLAG_OVR);
}

SPL_Status ADC_ITConfig(ADC_TypeDef *adc, uint32_t sources, uint32_t enable)
{
    SPL_Status st;

    SPL_REQUIRE(Adc_Valid(adc) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((sources != 0U) && ((sources & ~ADC_IT_SOURCES) == 0U) && (enable <= 1U), SPL_ERR_PARAM);
    st = Adc_NoConv(adc);
    if (st != SPL_OK)
    {
        return st;
    }
    adc->IER = (adc->IER & ~sources) | ((enable != 0U) ? sources : 0U);
    return SPL_OK;
}
