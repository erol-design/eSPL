/* TIM1..TIM8, TIM12..TIM17 driver, v0.5A slices 1..3 (Docs/v0.5_TIM_LPTIM_CONTRACT.md).
 * No static state, no waits. Classes (METHOD 1.11): the argument checks and the bus clock check are
 * SPL_REQUIRE (V, FULL only); hardware-changed conditions (CEN, ARPE interplay, stale flags) are
 * plain returns (R); the dead time / clock division guards of the power stage are plain returns at
 * every level (G). Written fields are masked at every level (M). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_tim.h"

/* Instance feature bits. */
#define TIMF_W32 0x01U  /* 32 bit counter (TIM2, TIM5) */
#define TIMF_RCR 0x02U  /* repetition counter */
#define TIMF_CMS 0x04U  /* centre aligned and down counting modes */
#define TIMF_DIR 0x08U  /* CR1.DIR (same instances as CMS) */
#define TIMF_SMCR 0x10U /* slave mode controller */
#define TIMF_BDTR 0x20U /* break and dead time (and CR2.CCPC) */
#define TIMF_CKD 0x40U  /* CR1.CKD (all but TIM6 / TIM7) */
#define TIMF_ADV 0x80U  /* TIM1 / TIM8: second break input (BDTR BK2*, AF2), MMS2 */

#define TIM_BUS_APB1L 1U
#define TIM_BUS_APB2 2U

typedef struct
{
    uint32_t base;
    uint32_t bus;
    uint32_t enable_mask;
    uint32_t features;
    uint32_t rep_max;
    uint32_t sr_mask;
    uint32_t it_mask;
    uint32_t ch_mask;
    uint32_t mms_max;      /* CR2.MMS upper limit, TIM_NO_MMS where the instance has none */
    uint32_t idle_mask;    /* CR2.OISx bits the instance has (OIS5 / OIS6 are never written) */
    uint32_t dma_mask;     /* DIER DMA request bits with a DMAMUX request line; 0 = no DMA */
    uint32_t dcr_reserved; /* bit n = word offset n from CR1 is reserved; TIM_NO_DCR = no DCR */
} Tim_Desc;

#define TIM_NO_MMS 0xFFU
#define TIM_NO_DCR 0xFFFFFFFFUL
/* Reserved word offsets inside the DCR window (RM register maps; provisional: the contract lists
 * only the TIM1 / 8, TIM2..5 and TIM15..17 gaps near 0x50 and 0x3C, the others are read from the
 * same maps and are on the strict side). Index 24 = AF1, 25 = AF2 (TIM1 / 8 only), 26 = TISEL. */
#define TIM_RES_ADV (1UL << 20U)
#define TIM_RES_GP ((1UL << 12U) | (1UL << 17U) | (0xFUL << 20U) | (1UL << 25U))
#define TIM_RES_15 ((1UL << 15U) | (1UL << 16U) | (0xFUL << 20U) | (1UL << 25U))
#define TIM_RES_16 ((1UL << 14U) | (1UL << 15U) | (1UL << 16U) | (0xFUL << 20U) | (1UL << 25U))
#define TIM_DCR_LAST 26U

/* Valid SR masks, DIER interrupt masks, channel sets: contract tables (RM SR / DIER descriptions).
 */
static const Tim_Desc tim_table[] = {
    {TIM1_BASE, TIM_BUS_APB2, RCC_APB2ENR_TIM1EN,
     TIMF_RCR | TIMF_CMS | TIMF_DIR | TIMF_SMCR | TIMF_BDTR | TIMF_CKD | TIMF_ADV, 0xFFFFU,
     0x00033FFFU, 0xFFU, 0x1555U, 7U, 0x7F00U, 0x7F00U, TIM_RES_ADV},
    {TIM8_BASE, TIM_BUS_APB2, RCC_APB2ENR_TIM8EN,
     TIMF_RCR | TIMF_CMS | TIMF_DIR | TIMF_SMCR | TIMF_BDTR | TIMF_CKD | TIMF_ADV, 0xFFFFU,
     0x00033FFFU, 0xFFU, 0x1555U, 7U, 0x7F00U, 0x7F00U, TIM_RES_ADV},
    {TIM2_BASE, TIM_BUS_APB1L, RCC_APB1LENR_TIM2EN,
     TIMF_W32 | TIMF_CMS | TIMF_DIR | TIMF_SMCR | TIMF_CKD, 0U, 0x00001E5FU, 0x5FU, 0x1111U, 7U, 0U,
     0x1F00U, TIM_RES_GP},
    {TIM3_BASE, TIM_BUS_APB1L, RCC_APB1LENR_TIM3EN, TIMF_CMS | TIMF_DIR | TIMF_SMCR | TIMF_CKD, 0U,
     0x00001E5FU, 0x5FU, 0x1111U, 7U, 0U, 0x5F00U, TIM_RES_GP},
    {TIM4_BASE, TIM_BUS_APB1L, RCC_APB1LENR_TIM4EN, TIMF_CMS | TIMF_DIR | TIMF_SMCR | TIMF_CKD, 0U,
     0x00001E5FU, 0x5FU, 0x1111U, 7U, 0U, 0x0F00U, TIM_RES_GP},
    {TIM5_BASE, TIM_BUS_APB1L, RCC_APB1LENR_TIM5EN,
     TIMF_W32 | TIMF_CMS | TIMF_DIR | TIMF_SMCR | TIMF_CKD, 0U, 0x00001E5FU, 0x5FU, 0x1111U, 7U, 0U,
     0x5F00U, TIM_RES_GP},
    {TIM6_BASE, TIM_BUS_APB1L, RCC_APB1LENR_TIM6EN, 0U, 0U, 0x00000001U, 0x01U, 0U, 2U, 0U, 0x0100U,
     TIM_NO_DCR},
    {TIM7_BASE, TIM_BUS_APB1L, RCC_APB1LENR_TIM7EN, 0U, 0U, 0x00000001U, 0x01U, 0U, 2U, 0U, 0x0100U,
     TIM_NO_DCR},
    {TIM12_BASE, TIM_BUS_APB1L, RCC_APB1LENR_TIM12EN, TIMF_SMCR | TIMF_CKD, 0U, 0x00000647U, 0x47U,
     0x0011U, 5U, 0U, 0U, TIM_NO_DCR},
    {TIM13_BASE, TIM_BUS_APB1L, RCC_APB1LENR_TIM13EN, TIMF_CKD, 0U, 0x00000203U, 0x03U, 0x0001U,
     TIM_NO_MMS, 0U, 0U, TIM_NO_DCR},
    {TIM14_BASE, TIM_BUS_APB1L, RCC_APB1LENR_TIM14EN, TIMF_CKD, 0U, 0x00000203U, 0x03U, 0x0001U,
     TIM_NO_MMS, 0U, 0U, TIM_NO_DCR},
    {TIM15_BASE, TIM_BUS_APB2, RCC_APB2ENR_TIM15EN, TIMF_RCR | TIMF_SMCR | TIMF_BDTR | TIMF_CKD,
     0xFFU, 0x000006E7U, 0xE7U, 0x0015U, 5U, 0x0700U, 0x6300U, TIM_RES_15},
    {TIM16_BASE, TIM_BUS_APB2, RCC_APB2ENR_TIM16EN, TIMF_RCR | TIMF_BDTR | TIMF_CKD, 0xFFU,
     0x000002A3U, 0xA3U, 0x0005U, TIM_NO_MMS, 0x0300U, 0x0300U, TIM_RES_16},
    {TIM17_BASE, TIM_BUS_APB2, RCC_APB2ENR_TIM17EN, TIMF_RCR | TIMF_BDTR | TIMF_CKD, 0xFFU,
     0x000002A3U, 0xA3U, 0x0005U, TIM_NO_MMS, 0x0300U, 0x0300U, TIM_RES_16},
};

#define TIM_COUNT ((uint32_t)(sizeof(tim_table) / sizeof(tim_table[0])))
#define TIM_DIER_DMA_BITS 0x7F00U
#define TIM_DIER_IT_BITS 0x00FFU
#define TIM_COMPLEMENTARY (TIM_CH1N | TIM_CH2N | TIM_CH3N)
#define TIM_SMS_ENCODER_MAX 3U
#define TIM_SMS_COMBINED 8U
#define TIM_CKD_MAX 2U
#define TIM_UIFREMAP_PERIOD_MAX 0x7FFFFFFFUL
#define TIM_BRK_SOURCE_MASK 0x0E07U /* BKINE, BKCMPxE, BKINP, BKCMPxP (AF1 / AF2 positions) */
#define TIM_AF_CLEAR_MASK 0x0F07U   /* the same plus the DFSDM bit 8, always written 0 */
#define TIM_BRK_ENABLES (TIM_BRK_BKIN | TIM_BRK_COMP1 | TIM_BRK_COMP2)
#define TIM_MMS2_BAD_MASK 0xFB00U /* MMS2 codes with an OC5 / OC6 source: 8, 9, 11..15 */
#define TIM_BDTR_FIELDS_NO_MOE (~TIM_BDTR_MOE)
#define TIM_CHANNEL_LOCK_FROM 2U /* BDTR.LOCK from which CCxP / OSSx are frozen */

/* Pure helpers (Tools/pure_checks.txt): arithmetic, table lookups or plain register reads. */

/* Table entry of an instance, NULL for anything else. */
static const Tim_Desc *Tim_Find(const TIM_TypeDef *tim)
{
    uint32_t i;

    for (i = 0U; i < TIM_COUNT; i++)
    {
        if ((uintptr_t)tim == (uintptr_t)tim_table[i].base)
        {
            return &tim_table[i];
        }
    }
    return NULL;
}

/* RCC_APB1LENR / RCC_APB2ENR enable bit of the instance. */
static uint32_t Tim_ClockOn(const Tim_Desc *d)
{
    uint32_t enr = (d->bus == TIM_BUS_APB2) ? RCC->APB2ENR : RCC->APB1LENR;

    return ((enr & d->enable_mask) != 0U) ? 1U : 0U;
}

static uint32_t Tim_Width(const Tim_Desc *d)
{
    return ((d->features & TIMF_W32) != 0U) ? 0xFFFFFFFFUL : 0xFFFFUL;
}

/* CR1.UIFREMAP = 1 on a 32 bit timer: counter bit 31 is the UIF copy. */
static uint32_t Tim_UifRemap32(const Tim_Desc *d, const TIM_TypeDef *tim)
{
    return (((d->features & TIMF_W32) != 0U) && ((tim->CR1 & TIM_CR1_UIFREMAP) != 0U)) ? 1U : 0U;
}

static uint32_t Tim_ChannelHas(const Tim_Desc *d, uint8_t ch)
{
    return ((ch >= 1U) && (ch <= 4U) && ((d->ch_mask & (1U << (((uint32_t)ch - 1U) * 4U))) != 0U))
               ? 1U
               : 0U;
}

/* CCxS field of channel ch (1..4) from CCMR1 / CCMR2: nonzero = input mode. */
static uint32_t Tim_ChannelInput(const TIM_TypeDef *tim, uint8_t ch)
{
    uint32_t ccmr = (ch <= 2U) ? tim->CCMR1 : tim->CCMR2;
    uint32_t shift = ((ch & 1U) != 0U) ? 0U : 8U;

    return (ccmr >> shift) & 3U;
}

/* SMCR.SMS: bits 2:0 plus bit 3 at SMCR bit 16 (RM 38.4.3), as one 4 bit code. */
static uint32_t Tim_Sms(const TIM_TypeDef *tim)
{
    uint32_t smcr = tim->SMCR;

    return (smcr & 7U) | (((smcr >> 16U) & 1U) << 3U);
}

/* CCER enable bit of the complementary output of channel ch exists on the instance. */
static uint32_t Tim_ChannelHasN(const Tim_Desc *d, uint8_t ch)
{
    return ((ch >= 1U) && (ch <= 4U) &&
            ((d->ch_mask & (1U << ((((uint32_t)ch - 1U) * 4U) + 2U))) != 0U))
               ? 1U
               : 0U;
}

/* CCMRx bits of channel ch (1..4) inside its register: the byte of the channel and OCxM[3]. */
static uint32_t Tim_CcmrHalf(uint8_t ch)
{
    return ((ch & 1U) != 0U) ? 0x000100FFUL : 0x0100FF00UL;
}

static uint32_t Tim_CcmrShift(uint8_t ch)
{
    return ((ch & 1U) != 0U) ? 0U : 8U;
}

/* SMCR.TS: bits 6:4 plus bits 21:20 as one 5 bit code. */
static uint32_t Tim_Ts(const TIM_TypeDef *tim)
{
    uint32_t smcr = tim->SMCR;

    return ((smcr >> 4U) & 7U) | (((smcr >> 20U) & 3U) << 3U);
}

/* Trigger codes that are internal trigger inputs: ITR0..ITR3 = 0..3, ITR4..ITR8 = 8..12. */
static uint32_t Tim_TsIsItr(uint32_t ts)
{
    return ((ts <= 3U) || ((ts >= 8U) && (ts <= 12U))) ? 1U : 0U;
}

/* MMS2 code with a source that only OC5 / OC6 can drive (nothing in this driver configures them).
 */
static uint32_t Tim_Mms2Refused(uint32_t code)
{
    return (code <= 15U) ? ((((TIM_MMS2_BAD_MASK >> code) & 1U) != 0U) ? 1U : 0U) : 1U;
}

/* BDTR image of a break / dead time configuration (MOE = 0; BK2* only where the instance has it).
 */
static uint32_t Tim_BdtrImage(const Tim_Desc *d, const TIM_BreakDeadTimeInitTypeDef *c)
{
    uint32_t v = (c->dead_time & 0xFFU) | ((c->lock_level & 3U) << TIM_BDTR_LOCK_Pos) |
                 ((c->off_state_idle & 1U) << TIM_BDTR_OSSI_Pos) |
                 ((c->off_state_run & 1U) << TIM_BDTR_OSSR_Pos) |
                 ((c->break_enable & 1U) << TIM_BDTR_BKE_Pos) |
                 ((c->break_active_high & 1U) << TIM_BDTR_BKP_Pos) |
                 ((c->auto_output_enable & 1U) << TIM_BDTR_AOE_Pos) |
                 ((c->break_filter & 0xFU) << TIM_BDTR_BKF_Pos);

    if ((d->features & TIMF_ADV) != 0U)
    {
        v |= ((c->break2_filter & 0xFU) << TIM_BDTR_BK2F_Pos) |
             ((c->break2_enable & 1U) << TIM_BDTR_BK2E_Pos) |
             ((c->break2_active_high & 1U) << TIM_BDTR_BK2P_Pos);
    }
    return v;
}

/* The break / dead time argument checks that hold at every level for a locking call (G criterion 5:
 * a masked or truncated value would freeze until reset). */
static uint32_t Tim_BreakRangeBad(const Tim_Desc *d, const TIM_BreakDeadTimeInitTypeDef *c)
{
    uint32_t adv = ((d->features & TIMF_ADV) != 0U) ? 1U : 0U;

    return ((c->lock_level > 3U) || (c->dead_time > 255U) || (c->break_filter > 15U) ||
            (c->break2_filter > 15U) || ((c->idle_states & ~d->idle_mask) != 0U) ||
            ((c->break_sources & ~TIM_BRK_SOURCE_MASK) != 0U) ||
            ((c->break2_sources & ~((adv != 0U) ? TIM_BRK_SOURCE_MASK : 0U)) != 0U))
               ? 1U
               : 0U;
}

/* SR flag that goes with the DIER bits of `bits` (UIE .. TIE one to one, BIE: BIF, B2IF, SBIF). */
static uint32_t Tim_StaleFlags(uint32_t sr, uint32_t bits)
{
    uint32_t stale = sr & bits & 0x7FU;

    if (((bits & TIM_IT_BREAK) != 0U) && ((sr & (TIM_SR_BIF | TIM_SR_B2IF | TIM_SR_SBIF)) != 0U))
    {
        stale |= TIM_IT_BREAK;
    }
    return stale;
}

/* TISEL: valid input selection codes per channel (bit n = code n), RM TISEL descriptions and the
 * contract table; 0 = the channel has no selector. TISEL fields sit 8 bits apart (TI1SEL [3:0],
 * TI2SEL [11:8], TI3SEL [19:16], TI4SEL [27:24]). */
typedef struct
{
    uint32_t base;
    uint32_t mask[4];
} Tim_Tisel;

static const Tim_Tisel tim_tisel[] = {
    {TIM1_BASE, {0x3U, 0x1U, 0x1U, 0x1U}}, {TIM8_BASE, {0x3U, 0x1U, 0x1U, 0x1U}},
    {TIM2_BASE, {0x1U, 0x1U, 0x1U, 0xFU}}, {TIM3_BASE, {0xFU, 0x1U, 0x1U, 0x1U}},
    {TIM4_BASE, {0x1U, 0x1U, 0x1U, 0x1U}}, {TIM5_BASE, {0x7U, 0x1U, 0x1U, 0x1U}},
    {TIM12_BASE, {0x3U, 0x1U, 0U, 0U}},    {TIM13_BASE, {0x1U, 0U, 0U, 0U}},
    {TIM14_BASE, {0x1U, 0U, 0U, 0U}},      {TIM15_BASE, {0x7FU, 0xFU, 0U, 0U}},
    {TIM16_BASE, {0xFU, 0U, 0U, 0U}},      {TIM17_BASE, {0xDU, 0U, 0U, 0U}},
};

#define TIM_TISEL_COUNT ((uint32_t)(sizeof(tim_tisel) / sizeof(tim_tisel[0])))

/* SMCR.TS valid codes per instance (bit n = code n): TI1F_ED / TI1FP1 / TI2FP2 and the connected
 * ITRx only (contract table "valid TS set"; ETRF = 7 is never valid in v0.5A). */
typedef struct
{
    uint32_t base;
    uint32_t mask;
} Tim_TsSet;

static const Tim_TsSet tim_ts[] = {
    {TIM1_BASE, 0x007FU}, {TIM8_BASE, 0x007FU}, {TIM2_BASE, 0x077FU},  {TIM3_BASE, 0x017FU},
    {TIM4_BASE, 0x007FU}, {TIM5_BASE, 0x1C7FU}, {TIM12_BASE, 0x007FU}, {TIM15_BASE, 0x007FU},
};

#define TIM_TS_COUNT ((uint32_t)(sizeof(tim_ts) / sizeof(tim_ts[0])))
#define TIM_SMS_MASK 0x10007UL
#define TIM_TS_MASK 0x300070UL
#define TIM_MODE_RESET_TRIGGER 8U
#define TIM_MODE_GATED 5U
#define TIM_MODE_EXT_CLOCK1 7U
#define TIM_TS_TI1F_ED 4U
#define TIM_TS_LAST 12U
#define TIM_CCER_CC1_CC2 (TIM_CH1 | TIM_CH2)
#define TIM_CCER_ENC_CLEAR 0x00AAU /* CC1P CC1NP CC2P CC2NP: bits 1, 3, 5, 7 */
#define TIM_CCMR1_ENC_CLEAR 0x0101FFFFUL

static uint32_t Tim_TiselMask(const TIM_TypeDef *tim, uint8_t ch)
{
    uint32_t i;

    for (i = 0U; i < TIM_TISEL_COUNT; i++)
    {
        if (((uintptr_t)tim == (uintptr_t)tim_tisel[i].base) && (ch >= 1U) && (ch <= 4U))
        {
            return tim_tisel[i].mask[ch - 1U];
        }
    }
    return 0U;
}

static uint32_t Tim_TsMask(const TIM_TypeDef *tim)
{
    uint32_t i;

    for (i = 0U; i < TIM_TS_COUNT; i++)
    {
        if ((uintptr_t)tim == (uintptr_t)tim_ts[i].base)
        {
            return tim_ts[i].mask;
        }
    }
    return 0U;
}

/* The instance has an encoder mode: slave mode controller and centre / direction counting (TIM1 /
 * 2 / 3 / 4 / 5 / 8; TIM12 / TIM15 have SMS codes 1..3 reserved). */
static uint32_t Tim_EncoderCapable(const Tim_Desc *d)
{
    return ((d->features & (TIMF_SMCR | TIMF_CMS)) == (TIMF_SMCR | TIMF_CMS)) ? 1U : 0U;
}

static uint32_t Tim_SlaveModeOk(uint32_t mode)
{
    return ((mode == 0U) || ((mode >= 4U) && (mode <= TIM_MODE_RESET_TRIGGER))) ? 1U : 0U;
}

/* trigger is a connected TS code of the instance. */
static uint32_t Tim_TsValid(const TIM_TypeDef *tim, uint32_t ts)
{
    return ((ts <= TIM_TS_LAST) && (((Tim_TsMask(tim) >> ts) & 1U) != 0U)) ? 1U : 0U;
}

/* SMCR bit image of a TS code (bits 6:4 and 21:20) and of an SMS code (bits 2:0 and 16). */
static uint32_t Tim_TsBits(uint32_t ts)
{
    return ((ts & 7U) << 4U) | (((ts >> 3U) & 3U) << 20U);
}

static uint32_t Tim_SmsBits(uint32_t sms)
{
    return (sms & 7U) | (((sms >> 3U) & 1U) << 16U);
}

/* DIER DMA request bit n + 8 goes with SR flag n (UIF, CC1IF..CC4IF, COMIF, TIF). */
static uint32_t Tim_DmaStale(uint32_t sr, uint32_t bits)
{
    return (sr & (bits >> 8U) & 0x7FU);
}

/* DCR window [base, base + length - 1] holds no reserved offset and ends at TISEL at the latest. */
static uint32_t Tim_DcrWindowOk(const Tim_Desc *d, uint32_t base, uint32_t length)
{
    if ((length < 1U) || (length > 18U) || (base > TIM_DCR_LAST) ||
        ((base + length - 1U) > TIM_DCR_LAST))
    {
        return 0U;
    }
    return (((d->dcr_reserved >> base) & ((1UL << length) - 1UL)) == 0U) ? 1U : 0U;
}

SPL_Status TIM_Init(TIM_TypeDef *tim, const TIM_InitTypeDef *cfg)
{
    const Tim_Desc *d = Tim_Find(tim);
    uint32_t cr1;
    uint32_t cms;
    uint32_t dir;
    uint32_t rd;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->prescaler <= 0xFFFFU, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->period >= 1U) && (cfg->period <= Tim_Width(d)), SPL_ERR_PARAM);
    SPL_REQUIRE(((d->features & TIMF_RCR) != 0U) ? (cfg->repetition <= d->rep_max)
                                                 : (cfg->repetition == 0U),
                SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->counter_mode <= TIM_COUNTER_CENTER3, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->counter_mode == TIM_COUNTER_UP) || ((d->features & TIMF_CMS) != 0U),
                SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->clock_division <= TIM_CKD_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->clock_division == 0U) || ((d->features & TIMF_CKD) != 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->auto_reload_preload <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->one_pulse <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->update_source <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->uif_remap <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(!(((d->features & TIMF_W32) != 0U) && (cfg->uif_remap != 0U) &&
                  (cfg->period > TIM_UIFREMAP_PERIOD_MAX)),
                SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!(((d->features & TIMF_SMCR) != 0U) && (cfg->one_pulse != 0U) &&
                  ((tim->SMCR & TIM_SMCR_MSM) != 0U) && (Tim_Sms(tim) == TIM_SMS_COMBINED)),
                SPL_ERR_STATE); /* ES0392 2.16.1 */
    /* G (every level): the dead time is counted in tDTS = CKD x tCK_INT and LOCK does not protect
     * CKD, so a locked or running dead time must not change under the bridge. */
    if (((d->features & TIMF_BDTR) != 0U) && ((tim->BDTR & (TIM_BDTR_DTG | TIM_BDTR_LOCK)) != 0U) &&
        (cfg->clock_division != ((tim->CR1 & TIM_CR1_CKD) >> TIM_CR1_CKD_Pos)))
    {
        return SPL_ERR_STATE;
    }
    /* R: CEN is changed by hardware (one pulse end, slave trigger). */
    rd = tim->CR1;
    if ((rd & TIM_CR1_CEN) != 0U)
    {
        return ((rd & TIM_CR1_OPM) != 0U) ? SPL_BUSY : SPL_ERR_STATE;
    }
    /* M: counter_mode maps to CMS / DIR with masks (a value outside 0..4 cannot reach a reserved
     * bit); DIR exists only where the instance has it. */
    cms = (cfg->counter_mode >= TIM_COUNTER_CENTER1) ? ((cfg->counter_mode - 1U) & 3U) : 0U;
    dir = ((cfg->counter_mode == TIM_COUNTER_DOWN) && ((d->features & TIMF_DIR) != 0U)) ? 1U : 0U;
    cr1 = (dir << TIM_CR1_DIR_Pos) | (cms << TIM_CR1_CMS_Pos) |
          ((cfg->clock_division & 3U) << TIM_CR1_CKD_Pos) |
          ((cfg->auto_reload_preload & 1U) << TIM_CR1_ARPE_Pos) |
          ((cfg->one_pulse & 1U) << TIM_CR1_OPM_Pos) |
          ((cfg->update_source & 1U) << TIM_CR1_URS_Pos) |
          ((cfg->uif_remap & 1U) << TIM_CR1_UIFREMAP_Pos);
    tim->PSC = cfg->prescaler & 0xFFFFU;
    tim->ARR = cfg->period;
    if ((d->features & TIMF_RCR) != 0U)
    {
        tim->RCR = cfg->repetition & d->rep_max;
    }
    tim->CR1 = cr1; /* UDIS = 0, CEN = 0 */
    return SPL_OK;
}

SPL_Status TIM_Enable(TIM_TypeDef *tim)
{
    const Tim_Desc *d = Tim_Find(tim);
    uint32_t primask;
    uint32_t cr1;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    /* Critical section (contract U-19): a TIM_Disable from an ISR between the read and the write
     * must not be undone. Three instructions besides the read-modify-write. */
    primask = __get_PRIMASK();
    __disable_irq();
    cr1 = tim->CR1;
    if ((cr1 & TIM_CR1_CEN) != 0U)
    {
        if (primask == 0U)
        {
            __enable_irq();
        }
        return ((cr1 & TIM_CR1_OPM) != 0U) ? SPL_BUSY : SPL_OK;
    }
    tim->CR1 = cr1 | TIM_CR1_CEN;
    if (primask == 0U)
    {
        __enable_irq();
    }
    return SPL_OK;
}

SPL_Status TIM_Disable(TIM_TypeDef *tim)
{
    const Tim_Desc *d = Tim_Find(tim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    tim->CR1 =
        tim->CR1 & ~TIM_CR1_CEN; /* DIR is written back as read (ignored where hardware owns it) */
    return SPL_OK;
}

SPL_Status TIM_GenerateUpdate(TIM_TypeDef *tim)
{
    const Tim_Desc *d = Tim_Find(tim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    tim->EGR = TIM_EGR_UG; /* write-only, self-clearing: a direct store, never read-modify-write */
    return SPL_OK;
}

SPL_Status TIM_SetAutoReload(TIM_TypeDef *tim, uint32_t period)
{
    const Tim_Desc *d = Tim_Find(tim);
    uint32_t cr1;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((period >= 1U) && (period <= Tim_Width(d)), SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!((Tim_UifRemap32(d, tim) != 0U) && (period > TIM_UIFREMAP_PERIOD_MAX)),
                SPL_ERR_PARAM);
    /* R: with ARPE = 0 a running counter may already be above the new ARR (a full wrap follows). */
    cr1 = tim->CR1;
    if (((cr1 & TIM_CR1_CEN) != 0U) && ((cr1 & TIM_CR1_ARPE) == 0U))
    {
        return SPL_ERR_STATE;
    }
    tim->ARR = period;
    return SPL_OK;
}

SPL_Status TIM_SetPrescaler(TIM_TypeDef *tim, uint32_t prescaler)
{
    const Tim_Desc *d = Tim_Find(tim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(prescaler <= 0xFFFFU, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!(((d->features & TIMF_SMCR) != 0U) && (prescaler != 0U) && (Tim_Sms(tim) >= 1U) &&
                  (Tim_Sms(tim) <= TIM_SMS_ENCODER_MAX)),
                SPL_ERR_STATE); /* RM 38.3.22: PSC = 0 in encoder mode */
    tim->PSC = prescaler & 0xFFFFU;
    return SPL_OK;
}

SPL_Status TIM_SetChannelsEnabled(TIM_TypeDef *tim, uint32_t mask, uint8_t on)
{
    const Tim_Desc *d = Tim_Find(tim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((mask != 0U) && ((mask & ~d->ch_mask) == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(on <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!(((d->features & TIMF_BDTR) != 0U) && ((tim->CR2 & TIM_CR2_CCPC) != 0U)),
                SPL_ERR_STATE);
    /* G (every level): complementary output without a dead time is a shoot-through. */
    if ((on != 0U) && ((mask & TIM_COMPLEMENTARY) != 0U) && ((d->features & TIMF_BDTR) != 0U) &&
        ((tim->BDTR & TIM_BDTR_DTG) == 0U))
    {
        return SPL_ERR_STATE;
    }
    if (on != 0U)
    {
        tim->CCER = tim->CCER | (mask & d->ch_mask);
    }
    else
    {
        tim->CCER = tim->CCER & ~(mask & d->ch_mask);
    }
    return SPL_OK;
}

SPL_Status TIM_SetCompare(TIM_TypeDef *tim, uint8_t ch, uint32_t compare)
{
    const Tim_Desc *d = Tim_Find(tim);
    volatile uint32_t *ccr;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ChannelHas(d, ch) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(compare <= Tim_Width(d), SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Tim_ChannelInput(tim, ch) == 0U,
                SPL_ERR_STATE); /* CCRx is read only in input mode */
    if (ch == 1U)
    {
        ccr = &tim->CCR1;
    }
    else if (ch == 2U)
    {
        ccr = &tim->CCR2;
    }
    else if (ch == 3U)
    {
        ccr = &tim->CCR3;
    }
    else
    {
        ccr = &tim->CCR4;
    }
    *ccr = compare & Tim_Width(d);
    return SPL_OK;
}

SPL_Status TIM_GetCounter(TIM_TypeDef *tim, TIM_CounterReading *rd)
{
    const Tim_Desc *d = Tim_Find(tim);
    uint32_t cr1;
    uint32_t cnt;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(rd != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    cr1 = tim->CR1;
    cnt = tim->CNT;
    if ((d->features & TIMF_W32) != 0U)
    {
        rd->count = ((cr1 & TIM_CR1_UIFREMAP) != 0U) ? (cnt & TIM_UIFREMAP_PERIOD_MAX) : cnt;
    }
    else
    {
        rd->count = cnt & 0xFFFFU;
    }
    rd->uif_copy = ((cr1 & TIM_CR1_UIFREMAP) != 0U) ? (cnt >> 31U) : 0U;
    rd->down = (((d->features & TIMF_DIR) != 0U) && ((cr1 & TIM_CR1_DIR) != 0U)) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status TIM_SetCounter(TIM_TypeDef *tim, uint32_t count)
{
    const Tim_Desc *d = Tim_Find(tim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(count <= Tim_Width(d), SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!((Tim_UifRemap32(d, tim) != 0U) && (count > TIM_UIFREMAP_PERIOD_MAX)),
                SPL_ERR_PARAM);
    tim->CNT = count & Tim_Width(d);
    return SPL_OK;
}

SPL_Status TIM_GetFlags(TIM_TypeDef *tim, uint32_t *flags)
{
    const Tim_Desc *d = Tim_Find(tim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    *flags = tim->SR & d->sr_mask;
    return SPL_OK;
}

SPL_Status TIM_ClearFlags(TIM_TypeDef *tim, uint32_t flags)
{
    const Tim_Desc *d = Tim_Find(tim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((flags != 0U) && ((flags & ~d->sr_mask) == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    /* All SR flags are rc_w0: 0 clears, 1 keeps. A single store of every flag but the cleared ones
     * (reserved bits 0); a read-modify-write would clear a flag that set in between. */
    tim->SR = d->sr_mask & ~flags;
    (void)tim->SR; /* METHOD 1.7: the clear has reached the peripheral before return */
    return SPL_OK;
}

SPL_Status TIM_InterruptConfig(TIM_TypeDef *tim, uint32_t mask)
{
    const Tim_Desc *d = Tim_Find(tim);
    uint32_t dier;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((mask & ~d->it_mask) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    dier = tim->DIER;
    /* R: a bit that turns on while its flag is set would raise a spurious interrupt at once. */
    if (Tim_StaleFlags(tim->SR, mask & ~dier) != 0U)
    {
        return SPL_ERR_STATE;
    }
    tim->DIER = (dier & TIM_DIER_DMA_BITS) | (mask & d->it_mask);
    return SPL_OK;
}

SPL_Status TIM_OutputCompareInit(TIM_TypeDef *tim, uint8_t ch, const TIM_OCInitTypeDef *cfg)
{
    const Tim_Desc *d = Tim_Find(tim);
    volatile uint32_t *ccmr;
    volatile uint32_t *ccr;
    uint32_t pos;
    uint32_t sh;
    uint32_t half;
    uint32_t image;
    uint32_t ccer;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ChannelHas(d, ch) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->mode <= TIM_OC_PWM2, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->compare <= Tim_Width(d), SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->inverted <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->inverted_n == 0U) ||
                    ((cfg->inverted_n == 1U) && (Tim_ChannelHasN(d, ch) != 0U)),
                SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->preload <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    pos = ((uint32_t)ch - 1U) * 4U;
    SPL_REQUIRE(
        (tim->CCER & ((1U << pos) | ((Tim_ChannelHasN(d, ch) != 0U) ? (4U << pos) : 0UL))) == 0U,
        SPL_ERR_STATE); /* CCxS is written only while CCxE = 0 (RM 38.4.7) */
    SPL_REQUIRE(!(((d->features & TIMF_BDTR) != 0U) && ((tim->CR2 & TIM_CR2_CCPC) != 0U)),
                SPL_ERR_STATE);
    SPL_REQUIRE(!(((d->features & TIMF_BDTR) != 0U) &&
                  (((tim->BDTR & TIM_BDTR_LOCK) >> TIM_BDTR_LOCK_Pos) >= TIM_CHANNEL_LOCK_FROM)),
                SPL_ERR_STATE);
    /* R: CEN is changed by hardware (one pulse end, slave trigger). */
    if ((tim->CR1 & TIM_CR1_CEN) != 0U)
    {
        return SPL_ERR_STATE;
    }
    sh = Tim_CcmrShift(ch);
    half = Tim_CcmrHalf(ch);
    /* CCxS = 00, OCxFE = 0, OCxPE, OCxM[2:0], OCxCE = 0, OCxM[3] = 0: masks keep the value in
     * range. */
    image = ((((cfg->preload & 1U) << 3U) | ((cfg->mode & 7U) << 4U)) << sh);
    ccmr = (ch <= 2U) ? &tim->CCMR1 : &tim->CCMR2;
    *ccmr = (*ccmr & ~half) | image;
    ccer = tim->CCER & ~((2U << pos) | (8U << pos)); /* CCxP and CCxNP; CCxE / CCxNE kept */
    ccer |= ((cfg->inverted & 1U) << (pos + 1U)) | ((cfg->inverted_n & 1U) << (pos + 3U));
    tim->CCER = ccer;
    if (ch == 1U)
    {
        ccr = &tim->CCR1;
    }
    else if (ch == 2U)
    {
        ccr = &tim->CCR2;
    }
    else if (ch == 3U)
    {
        ccr = &tim->CCR3;
    }
    else
    {
        ccr = &tim->CCR4;
    }
    *ccr = cfg->compare &
           Tim_Width(d); /* after the switch to output mode: CCRx is read only in input mode */
    return SPL_OK;
}

/* 1 when BDTR.LOCK freezes the channel polarity bits (CCxP / CCxNP; CCL-2 TIM LOCK check: the
 * contract gives every channel API LOCK >= 2 -> STATE, not only TIM_OutputCompareInit). */
static uint32_t Tim_ChannelLocked(const TIM_TypeDef *tim, const Tim_Desc *d)
{
    return (((d->features & TIMF_BDTR) != 0U) &&
            (((tim->BDTR & TIM_BDTR_LOCK) >> TIM_BDTR_LOCK_Pos) >= TIM_CHANNEL_LOCK_FROM))
               ? 1U
               : 0U;
}

SPL_Status TIM_InputCaptureInit(TIM_TypeDef *tim, uint8_t ch, const TIM_ICInitTypeDef *cfg)
{
    const Tim_Desc *d = Tim_Find(tim);
    volatile uint32_t *ccmr;
    uint32_t pos;
    uint32_t sh;
    uint32_t partner;
    uint32_t ccer;
    uint32_t p_bit;
    uint32_t np_bit;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ChannelHas(d, ch) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->selection >= TIM_IC_SELECT_DIRECT) && (cfg->selection <= TIM_IC_SELECT_TRC),
                SPL_ERR_PARAM);
    partner = (((uint32_t)ch & 1U) != 0U) ? ((uint32_t)ch + 1U) : ((uint32_t)ch - 1U);
    SPL_REQUIRE((cfg->selection != TIM_IC_SELECT_INDIRECT) ||
                    (Tim_ChannelHas(d, (uint8_t)partner) != 0U),
                SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->selection != TIM_IC_SELECT_TRC) || ((d->features & TIMF_SMCR) != 0U),
                SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->polarity <= TIM_IC_BOTH, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->prescaler <= 3U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->filter <= 15U, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    pos = ((uint32_t)ch - 1U) * 4U;
    SPL_REQUIRE((tim->CCER & (1U << pos)) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Tim_ChannelLocked(tim, d) == 0U, SPL_ERR_STATE); /* IC: CCxP frozen by LOCK */
    SPL_REQUIRE(!((cfg->selection == TIM_IC_SELECT_TRC) && (Tim_TsIsItr(Tim_Ts(tim)) == 0U)),
                SPL_ERR_STATE); /* TRC works only with an internal trigger input (RM 38.4.7) */
    if ((tim->CR1 & TIM_CR1_CEN) != 0U)
    {
        return SPL_ERR_STATE; /* R */
    }
    sh = Tim_CcmrShift(ch);
    ccmr = (ch <= 2U) ? &tim->CCMR1 : &tim->CCMR2;
    /* the whole channel half is replaced: CCxS, ICxPSC, ICxF, the output bits (OCxM[3]) cleared */
    *ccmr =
        (*ccmr & ~Tim_CcmrHalf(ch)) |
        (((cfg->selection & 3U) | ((cfg->prescaler & 3U) << 2U) | ((cfg->filter & 15U) << 4U)) << sh);
    p_bit = 2U << pos;
    np_bit = 8U << pos;
    ccer = tim->CCER & ~(p_bit | np_bit);
    if (cfg->polarity == TIM_IC_FALLING)
    {
        ccer |= p_bit;
    }
    else if (cfg->polarity == TIM_IC_BOTH)
    {
        ccer |= p_bit | np_bit;
    }
    else
    {
        /* rising: both 0 */
    }
    tim->CCER = ccer;
    return SPL_OK;
}

SPL_Status TIM_ReadCapture(TIM_TypeDef *tim, uint8_t ch, uint32_t *value)
{
    const Tim_Desc *d = Tim_Find(tim);
    uint32_t sr;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ChannelHas(d, ch) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(value != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Tim_ChannelInput(tim, ch) != 0U,
                SPL_ERR_STATE); /* an output channel is no capture */
    sr = tim->SR;
    /* R: overcapture first, the data and CCxIF stay (nothing is read, METHOD 1.8). */
    if ((sr & (1U << (8U + (uint32_t)ch))) != 0U)
    {
        return SPL_ERR_HW;
    }
    if ((sr & (1U << ch)) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    if (ch == 1U)
    {
        *value = tim->CCR1; /* this read clears CCxIF */
    }
    else if (ch == 2U)
    {
        *value = tim->CCR2;
    }
    else if (ch == 3U)
    {
        *value = tim->CCR3;
    }
    else
    {
        *value = tim->CCR4;
    }
    return SPL_OK;
}

SPL_Status TIM_SetMasterTrigger(TIM_TypeDef *tim, const TIM_MasterTriggerTypeDef *cfg)
{
    const Tim_Desc *d = Tim_Find(tim);
    uint32_t cr2;
    uint32_t adv;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((d->mms_max != TIM_NO_MMS) && (cfg->trgo <= d->mms_max), SPL_ERR_PARAM);
    adv = ((d->features & TIMF_ADV) != 0U) ? 1U : 0U;
    SPL_REQUIRE(((adv != 0U) && (cfg->trgo2 <= 15U) && (Tim_Mms2Refused(cfg->trgo2) == 0U)) ||
                    ((adv == 0U) && (cfg->trgo2 == 0U)),
                SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    if ((tim->CR1 & TIM_CR1_CEN) != 0U)
    {
        return SPL_ERR_STATE; /* R: a source change while running can raise a false TRGO */
    }
    cr2 = tim->CR2 & ~TIM_CR2_MMS;
    cr2 |= (cfg->trgo & 7U) << TIM_CR2_MMS_Pos;
    if (adv != 0U)
    {
        cr2 = (cr2 & ~TIM_CR2_MMS2) | ((cfg->trgo2 & 15U) << TIM_CR2_MMS2_Pos);
    }
    tim->CR2 = cr2;
    return SPL_OK;
}

SPL_Status TIM_BreakDeadTimeInit(TIM_TypeDef *tim, const TIM_BreakDeadTimeInitTypeDef *cfg)
{
    const Tim_Desc *d = Tim_Find(tim);
    uint32_t adv;
    uint32_t image;
    uint32_t idle;
    uint32_t bdtr;

    SPL_REQUIRE((d != NULL) && ((d->features & TIMF_BDTR) != 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    adv = ((d->features & TIMF_ADV) != 0U) ? 1U : 0U;
    SPL_REQUIRE((cfg->dead_time <= 255U) && (cfg->lock_level <= 3U), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->off_state_run <= 1U) && (cfg->off_state_idle <= 1U) &&
                    (cfg->auto_output_enable <= 1U) && (cfg->break_enable <= 1U) &&
                    (cfg->break_active_high <= 1U) && (cfg->break_filter <= 15U),
                SPL_ERR_PARAM);
    SPL_REQUIRE((adv != 0U) ? ((cfg->break2_enable <= 1U) && (cfg->break2_active_high <= 1U) &&
                               (cfg->break2_filter <= 15U))
                            : ((cfg->break2_enable == 0U) && (cfg->break2_active_high == 0U) &&
                               (cfg->break2_filter == 0U) && (cfg->break2_sources == 0U)),
                SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->idle_states & ~d->idle_mask) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->break_sources & ~TIM_BRK_SOURCE_MASK) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->break2_sources & ~TIM_BRK_SOURCE_MASK) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->lock_level != 0U) || (cfg->lock_key == 0U), SPL_ERR_PARAM);
    /* G (every level): a second break needs OSSR = OSSI = 1 (RM 38.4.20), an armed break needs a
     * source (AF1 / AF2 written without any would also drop the reset BKINE), and a locking call
     * must have every field in range: the lock freezes a masked, "corrected" value until reset. */
    if ((cfg->break2_enable != 0U) && ((cfg->off_state_run == 0U) || (cfg->off_state_idle == 0U)))
    {
        return SPL_ERR_PARAM;
    }
    if (((cfg->break_enable != 0U) && ((cfg->break_sources & TIM_BRK_ENABLES) == 0U)) ||
        ((cfg->break2_enable != 0U) && ((cfg->break2_sources & TIM_BRK_ENABLES) == 0U)))
    {
        return SPL_ERR_PARAM;
    }
    if ((cfg->lock_level != 0U) && (Tim_BreakRangeBad(d, cfg) != 0U))
    {
        return SPL_ERR_PARAM;
    }
    /* K (every level): the lock cannot be undone until a reset of the timer. */
    if ((cfg->lock_level != 0U) && (cfg->lock_key != TIM_BREAK_LOCK_KEY))
    {
        return SPL_ERR_PARAM;
    }
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    /* G: a frozen BDTR would ignore the new image and the call would still return OK. */
    if ((tim->BDTR & TIM_BDTR_LOCK) != 0U)
    {
        return SPL_ERR_STATE;
    }
    /* G: an enabled complementary output without a dead time is a shoot-through. */
    if ((cfg->dead_time == 0U) && ((tim->CCER & TIM_COMPLEMENTARY) != 0U))
    {
        return SPL_ERR_STATE;
    }
    /* R: MOE is changed by hardware (break, AOE). */
    if ((tim->BDTR & TIM_BDTR_MOE) != 0U)
    {
        return SPL_ERR_STATE;
    }
    image = Tim_BdtrImage(d, cfg);
    idle = cfg->idle_states & d->idle_mask;
    tim->AF1 = (tim->AF1 & ~TIM_AF_CLEAR_MASK) | (cfg->break_sources & TIM_BRK_SOURCE_MASK);
    if (adv != 0U)
    {
        tim->AF2 = cfg->break2_sources & TIM_BRK_SOURCE_MASK;
    }
    tim->CR2 = (tim->CR2 & ~d->idle_mask) | idle;
    tim->BDTR = image; /* MOE = 0; LOCK freezes here */
    (void)tim->BDTR;   /* BKE / BKP take one APB cycle (RM 38.3.16) */
    bdtr = tim->BDTR;
    if (((bdtr & TIM_BDTR_FIELDS_NO_MOE) != image) || ((tim->CR2 & d->idle_mask) != idle))
    {
        return SPL_ERR_STATE; /* the registers were written; the protection asked for is not there
                               */
    }
    return SPL_OK;
}

SPL_Status TIM_EnableMainOutput(TIM_TypeDef *tim)
{
    const Tim_Desc *d = Tim_Find(tim);
    uint32_t primask;
    uint32_t n;

    SPL_REQUIRE((d != NULL) && ((d->features & TIMF_BDTR) != 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    /* G (every level): the last wall before the power stage comes alive. */
    if (((tim->CCER & TIM_COMPLEMENTARY) != 0U) && ((tim->BDTR & TIM_BDTR_DTG) == 0U))
    {
        return SPL_ERR_STATE;
    }
    /* R: MOE cannot be set while the break input is active and BIF / B2IF cannot be cleared then.
     */
    if ((tim->SR & d->sr_mask & (TIM_SR_BIF | TIM_SR_B2IF | TIM_SR_SBIF)) != 0U)
    {
        return SPL_ERR_HW;
    }
    primask = __get_PRIMASK();
    __disable_irq();
    tim->BDTR = tim->BDTR | TIM_BDTR_MOE;
    if (primask == 0U)
    {
        __enable_irq();
    }
    for (n = 0U; n < TIM_MOE_READBACK_READS; n++)
    {
        if ((tim->BDTR & TIM_BDTR_MOE) != 0U)
        {
            return SPL_OK;
        }
    }
    return SPL_ERR_HW; /* written, but the outputs are not driven (a hardware state, not a time-out)
                        */
}

SPL_Status TIM_DisableMainOutput(TIM_TypeDef *tim)
{
    const Tim_Desc *d = Tim_Find(tim);

    SPL_REQUIRE((d != NULL) && ((d->features & TIMF_BDTR) != 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    tim->BDTR = tim->BDTR & ~TIM_BDTR_MOE;
    return SPL_OK;
}

SPL_Status TIM_GetBreakStatus(TIM_TypeDef *tim, TIM_BreakStatus *st)
{
    const Tim_Desc *d = Tim_Find(tim);
    uint32_t bdtr;

    SPL_REQUIRE((d != NULL) && ((d->features & TIMF_BDTR) != 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(st != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    bdtr = tim->BDTR;
    st->moe = ((bdtr & TIM_BDTR_MOE) != 0U) ? 1U : 0U;
    st->lock_level = (bdtr & TIM_BDTR_LOCK) >> TIM_BDTR_LOCK_Pos;
    return SPL_OK;
}

SPL_Status TIM_CalcDeadTimeCode(uint32_t dts_hz, uint32_t dead_time_ns, uint8_t *dtg)
{
    uint64_t ticks;
    uint32_t m;
    uint32_t code;

    SPL_REQUIRE(dtg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(dts_hz != 0U, SPL_ERR_PARAM);
    ticks = ((uint64_t)dead_time_ns * (uint64_t)dts_hz + 999999999ULL) / 1000000000ULL;
    SPL_REQUIRE(ticks <= 1008ULL, SPL_ERR_PARAM);
    if (ticks <= 127ULL)
    {
        code = (uint32_t)ticks;
    }
    else if (ticks <= 254ULL)
    {
        m = ((uint32_t)ticks + 1U) / 2U; /* (64 + n) x 2 tDTS, m = 64 + n */
        code = 0x80U | (m - 64U);
    }
    else if (ticks <= 504ULL)
    {
        m = ((uint32_t)ticks + 7U) / 8U; /* (32 + n) x 8 tDTS */
        code = 0xC0U | (m - 32U);
    }
    else
    {
        m = ((uint32_t)ticks + 15U) / 16U; /* (32 + n) x 16 tDTS */
        code = 0xE0U | (m - 32U);
    }
    *dtg = (uint8_t)code;
    return SPL_OK;
}

SPL_Status TIM_SetInputSelect(TIM_TypeDef *tim, uint8_t ch, uint32_t sel)
{
    const Tim_Desc *d = Tim_Find(tim);
    uint32_t shift;

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    /* the TISEL table has a nonzero set only for channels the instance has */
    SPL_REQUIRE((sel <= 15U) && (((Tim_TiselMask(tim, ch) >> sel) & 1U) != 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    /* a source change under an enabled capture channel may latch a false edge (strict choice) */
    SPL_REQUIRE((tim->CCER & (1U << (((uint32_t)ch - 1U) * 4U))) == 0U, SPL_ERR_STATE);
    shift = ((uint32_t)ch - 1U) * 8U;
    tim->TISEL = (tim->TISEL & ~(0xFU << shift)) | ((sel & 0xFU) << shift);
    return SPL_OK;
}

SPL_Status TIM_EncoderInit(TIM_TypeDef *tim, const TIM_EncoderInitTypeDef *cfg)
{
    const Tim_Desc *d = Tim_Find(tim);

    SPL_REQUIRE((d != NULL) && (Tim_EncoderCapable(d) != 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->mode >= TIM_ENCODER_X2_TI1) && (cfg->mode <= TIM_ENCODER_X4), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->ti1_inverted <= 1U) && (cfg->ti2_inverted <= 1U), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->ti1_filter <= 15U) && (cfg->ti2_filter <= 15U), SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((tim->CCER & TIM_CCER_CC1_CC2) == 0U, SPL_ERR_STATE); /* CCxS needs CCxE = 0 */
    SPL_REQUIRE(Tim_ChannelLocked(tim, d) == 0U, SPL_ERR_STATE);      /* ENC: CCxP frozen by LOCK */
    SPL_REQUIRE((tim->SMCR & TIM_SMCR_ECE) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE(tim->PSC == 0U, SPL_ERR_STATE);     /* RM 38.3.22: prescaler must be zero */
    SPL_REQUIRE(Tim_Sms(tim) == 0U, SPL_ERR_STATE); /* TIM_SlaveInit(DISABLED) first */
    if ((tim->CR1 & TIM_CR1_CEN) != 0U)
    {
        return SPL_ERR_STATE; /* R */
    }
    /* both channels become direct inputs; CCxNP stays 0 (RM: must be low in encoder mode) */
    tim->CCMR1 = (tim->CCMR1 & ~TIM_CCMR1_ENC_CLEAR) | 1U | ((cfg->ti1_filter & 15U) << 4U) |
                 (1U << 8U) | ((cfg->ti2_filter & 15U) << 12U);
    tim->CCER = (tim->CCER & ~TIM_CCER_ENC_CLEAR) | ((cfg->ti1_inverted & 1U) << 1U) |
                ((cfg->ti2_inverted & 1U) << 5U);
    tim->SMCR = (tim->SMCR & ~TIM_SMS_MASK) | Tim_SmsBits(cfg->mode);
    return SPL_OK;
}

SPL_Status TIM_SlaveInit(TIM_TypeDef *tim, const TIM_SlaveInitTypeDef *cfg)
{
    const Tim_Desc *d = Tim_Find(tim);

    SPL_REQUIRE((d != NULL) && ((d->features & TIMF_SMCR) != 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_SlaveModeOk(cfg->mode) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->master_slave <= 1U, SPL_ERR_PARAM);
    /* DISABLED clears TS and MSM: it takes neither a trigger nor MSM (no silent ignoring) */
    SPL_REQUIRE(!((cfg->mode == 0U) && ((cfg->master_slave != 0U) || (cfg->trigger != 0U))),
                SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->mode == 0U) || (Tim_TsValid(tim, cfg->trigger) != 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(!((cfg->mode == TIM_MODE_GATED) && (cfg->trigger == TIM_TS_TI1F_ED)),
                SPL_ERR_PARAM); /* TI1F_ED gives a pulse, gated mode waits for a level */
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(!(((tim->CR1 & TIM_CR1_OPM) != 0U) && (cfg->master_slave != 0U) &&
                  (cfg->mode == TIM_MODE_RESET_TRIGGER)),
                SPL_ERR_STATE); /* ES0392 2.16.1 */
    SPL_REQUIRE(!((Tim_Sms(tim) != 0U) && (cfg->mode != 0U)),
                SPL_ERR_STATE); /* TS changes only with SMS = 0: DISABLED first */
    SPL_REQUIRE(!(((tim->SMCR & TIM_SMCR_ECE) != 0U) && (cfg->mode == TIM_MODE_EXT_CLOCK1)),
                SPL_ERR_STATE);
    if (((tim->CR1 & TIM_CR1_CEN) != 0U) && (cfg->mode != 0U))
    {
        return SPL_ERR_STATE; /* R: a trigger mode may set CEN by hardware: TIM_Disable first */
    }
    if (cfg->mode == 0U)
    {
        /* SMS first, TS and MSM in a second store (TS changes only with SMS = 0) */
        tim->SMCR = tim->SMCR & ~TIM_SMS_MASK;
        tim->SMCR = tim->SMCR & ~(TIM_TS_MASK | TIM_SMCR_MSM);
        return SPL_OK;
    }
    tim->SMCR = (tim->SMCR & ~(TIM_SMS_MASK | TIM_TS_MASK | TIM_SMCR_MSM)) |
                Tim_TsBits(cfg->trigger) | ((cfg->master_slave & 1U) << TIM_SMCR_MSM_Pos);
    tim->SMCR = tim->SMCR | Tim_SmsBits(cfg->mode);
    return SPL_OK;
}

SPL_Status TIM_DmaRequestConfig(TIM_TypeDef *tim, uint32_t mask)
{
    const Tim_Desc *d = Tim_Find(tim);
    uint32_t dier;

    SPL_REQUIRE((d != NULL) && (d->dma_mask != 0U), SPL_ERR_PARAM);
    SPL_REQUIRE((mask & ~d->dma_mask) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    dier = tim->DIER;
    /* R: a request that turns on while its flag is set is raised at once */
    if (Tim_DmaStale(tim->SR, mask & ~dier) != 0U)
    {
        return SPL_ERR_STATE;
    }
    tim->DIER = (dier & TIM_DIER_IT_BITS) | (mask & d->dma_mask);
    return SPL_OK;
}

SPL_Status TIM_DmaBurstConfig(TIM_TypeDef *tim, uint32_t base, uint32_t length)
{
    const Tim_Desc *d = Tim_Find(tim);

    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM); /* no DCR: every offset is reserved */
    SPL_REQUIRE(Tim_DcrWindowOk(d, base, length) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Tim_ClockOn(d) != 0U, SPL_ERR_STATE);
    tim->DCR = (((length - 1U) & 0x1FU) << 8U) | (base & 0x1FU);
    return SPL_OK;
}
