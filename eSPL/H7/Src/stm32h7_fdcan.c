/* FDCAN driver, v0.6 slice A (Docs/v0.6_FDCAN_CONTRACT.md FDCAN-2, FDCAN-4, FDCAN-5, FDCAN-8 and the
 * configuration state machine). No static state, no waits. Classes (METHOD 1.12): argument checks and
 * the "wrong configuration state" sequence checks are SPL_REQUIRE (V, FULL only); the transmission
 * pending answer (BUSY), the endian probe and every read-back mismatch (HW) are plain returns at every
 * level (hardware events). All message RAM accesses are single 32 bit word accesses through volatile
 * pointers (CAN-12b, CAN-12c). */
#define SPL_LIBRARY_BUILD 1
#include <stddef.h>
#include "stm32h7_fdcan.h"
#include "stm32h7_fdcan_run.h"

#define FDCAN_ENDN_VALUE 0x87654321UL /* RM 56.5.2 */

/* CCU calibration configuration (RM 56.7.2); CMSIS has no bit macros for the CCU. */
#define FDCAN_CCU_CCFG_BCC (1UL << 6U)
#define FDCAN_CCU_CCFG_CDIV_Pos 16U
#define FDCAN_CCU_CCFG_CDIV_Msk (0xFUL << FDCAN_CCU_CCFG_CDIV_Pos)

/* CCCR bits the policy of FDCAN_Init clears (CAN-01a, errata 2.24.3 EFBI, 2.24.5 DAR). */
#define FDCAN_CCCR_POLICY                                                                          \
    (FDCAN_CCCR_NISO | FDCAN_CCCR_TXP | FDCAN_CCCR_EFBI | FDCAN_CCCR_PXHD | FDCAN_CCCR_BRSE |      \
     FDCAN_CCCR_FDOE | FDCAN_CCCR_TEST | FDCAN_CCCR_DAR | FDCAN_CCCR_MON | FDCAN_CCCR_CSR |        \
     FDCAN_CCCR_ASM)

#define FDCAN_SFT_DISABLED 0xC0000000UL /* standard filter element S0 with SFT = 11 */
#define FDCAN_WORD_ADDR(w) (((uint32_t)(w) & 0x3FFFU) << 2U) /* 14 bit word address at bits 15:2 */

static uint32_t Fdcan_Valid(const FDCAN_GlobalTypeDef *can)
{
    return ((can == FDCAN1) || (can == FDCAN2)) ? 1U : 0U;
}

static FDCAN_GlobalTypeDef *Fdcan_Other(const FDCAN_GlobalTypeDef *can)
{
    return (can == FDCAN1) ? FDCAN2 : FDCAN1;
}

static volatile uint32_t *Fdcan_Ram(uint32_t word)
{
    return (volatile uint32_t *)((uintptr_t)SRAMCAN_BASE + ((uintptr_t)word * 4U));
}

uint32_t FDCAN_CcuClock(uint32_t cdiv_code, uint32_t ker_hz)
{
    uint32_t div;

    if (cdiv_code > 15U)
    {
        return 0U;
    }
    div = (cdiv_code == 0U) ? 1U : (2U * cdiv_code);
    return ker_hz / div;
}

SPL_Status FDCAN_CcuInit(uint32_t cdiv_code, uint32_t ker_hz, uint32_t pclk1_hz)
{
    uint32_t cccr;
    uint32_t ccfg;
    uint32_t want;

    SPL_REQUIRE(cdiv_code <= 15U, SPL_ERR_PARAM);
    SPL_REQUIRE((ker_hz != 0U) && (pclk1_hz != 0U), SPL_ERR_PARAM);
    SPL_REQUIRE(FDCAN_CcuClock(cdiv_code, ker_hz) <= pclk1_hz, SPL_ERR_PARAM);
    SPL_REQUIRE((RCC->APB1HENR & RCC_APB1HENR_FDCANEN) != 0U, SPL_ERR_STATE);
    cccr = FDCAN1->CCCR;
    SPL_REQUIRE((cccr & (FDCAN_CCCR_INIT | FDCAN_CCCR_CCE)) == (FDCAN_CCCR_INIT | FDCAN_CCCR_CCE),
                SPL_ERR_STATE);
    ccfg = FDCAN_CCU->CCFG;
    want = (ccfg & ~(FDCAN_CCU_CCFG_BCC | FDCAN_CCU_CCFG_CDIV_Msk)) | FDCAN_CCU_CCFG_BCC |
           (cdiv_code << FDCAN_CCU_CCFG_CDIV_Pos);
    if ((((ccfg ^ want) & (FDCAN_CCU_CCFG_BCC | FDCAN_CCU_CCFG_CDIV_Msk)) != 0U) &&
        ((FDCAN2->CCCR & FDCAN_CCCR_INIT) == 0U))
    {
        return SPL_ERR_STATE; /* the time quantum clock of a running FDCAN2 would change */
    }
    FDCAN_CCU->CCFG = want;
    if ((FDCAN_CCU->CCFG & (FDCAN_CCU_CCFG_BCC | FDCAN_CCU_CCFG_CDIV_Msk)) !=
        (want & (FDCAN_CCU_CCFG_BCC | FDCAN_CCU_CCFG_CDIV_Msk)))
    {
        return SPL_ERR_HW; /* HW-180 */
    }
    return SPL_OK;
}

SPL_Status FDCAN_RequestInit(FDCAN_GlobalTypeDef *can)
{
    uint32_t cccr;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    cccr = can->CCCR;
    if ((cccr & FDCAN_CCCR_INIT) != 0U)
    {
        return SPL_OK;
    }
    if (can->TXBRP != 0U)
    {
        return SPL_BUSY; /* abort the pending transmission first */
    }
    can->CCCR = cccr | FDCAN_CCCR_INIT;
    return SPL_OK;
}

SPL_Status FDCAN_InitState(FDCAN_GlobalTypeDef *can, uint32_t *init, uint32_t *cce)
{
    uint32_t cccr;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((init != NULL) && (cce != NULL), SPL_ERR_PARAM);
    cccr = can->CCCR;
    *init = ((cccr & FDCAN_CCCR_INIT) != 0U) ? 1U : 0U;
    *cce = ((cccr & FDCAN_CCCR_CCE) != 0U) ? 1U : 0U;
    return SPL_OK;
}

SPL_Status FDCAN_EnterConfig(FDCAN_GlobalTypeDef *can)
{
    uint32_t cccr;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    cccr = can->CCCR;
    SPL_REQUIRE((cccr & FDCAN_CCCR_INIT) != 0U, SPL_ERR_STATE);
    if ((cccr & FDCAN_CCCR_CCE) != 0U)
    {
        return SPL_OK;
    }
    if (can->TXBRP != 0U)
    {
        return SPL_BUSY; /* CCE would clear TXBRP / TXBTO / TXBCF */
    }
    can->CCCR = cccr | FDCAN_CCCR_CCE;
    if ((can->CCCR & FDCAN_CCCR_CCE) == 0U)
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status FDCAN_LeaveInit(FDCAN_GlobalTypeDef *can)
{
    uint32_t cccr;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    cccr = can->CCCR;
    if ((cccr & FDCAN_CCCR_INIT) == 0U)
    {
        return SPL_OK;
    }
    can->CCCR = cccr & ~(FDCAN_CCCR_INIT | FDCAN_CCCR_CCE);
    return SPL_OK;
}

/* ---- bit timing ---- */

static uint32_t Fdcan_NbtpImage(const FDCAN_BitTiming *t)
{
    return (((uint32_t)t->sjw - 1U) << FDCAN_NBTP_NSJW_Pos) |
           (((uint32_t)t->prescaler - 1U) << FDCAN_NBTP_NBRP_Pos) |
           (((uint32_t)t->seg1 - 1U) << FDCAN_NBTP_NTSEG1_Pos) |
           (((uint32_t)t->seg2 - 1U) << FDCAN_NBTP_NTSEG2_Pos);
}

static uint32_t Fdcan_DbtpImage(const FDCAN_DataTiming *d)
{
    return ((uint32_t)d->tdc << FDCAN_DBTP_TDC_Pos) |
           (((uint32_t)d->t.prescaler - 1U) << FDCAN_DBTP_DBRP_Pos) |
           (((uint32_t)d->t.seg1 - 1U) << FDCAN_DBTP_DTSEG1_Pos) |
           (((uint32_t)d->t.seg2 - 1U) << FDCAN_DBTP_DTSEG2_Pos) |
           (((uint32_t)d->t.sjw - 1U) << FDCAN_DBTP_DSJW_Pos);
}

static uint32_t Fdcan_TdcrImage(const FDCAN_DataTiming *d)
{
    return ((uint32_t)d->tdco << FDCAN_TDCR_TDCO_Pos) | ((uint32_t)d->tdcf << FDCAN_TDCR_TDCF_Pos);
}

/* time quanta per bit times the prescaler: smaller = faster bit rate at the same time quantum clock */
static uint32_t Fdcan_BitTicks(const FDCAN_BitTiming *t)
{
    return (uint32_t)t->prescaler * (1U + (uint32_t)t->seg1 + (uint32_t)t->seg2);
}

static uint32_t Fdcan_DataTimingOk(const FDCAN_DataTiming *d)
{
    uint32_t ok = 1U;

    if ((FDCAN_BitTimingValid(FDCAN_PHASE_DATA, &d->t) == 0U) || (d->tdc > 1U) || (d->tdco > 127U) ||
        (d->tdcf > 127U))
    {
        ok = 0U;
    }
    return ok;
}

static SPL_Status Fdcan_WriteNominal(FDCAN_GlobalTypeDef *can, const FDCAN_BitTiming *t)
{
    uint32_t v = Fdcan_NbtpImage(t);

    can->NBTP = v;
    return (can->NBTP == v) ? SPL_OK : SPL_ERR_HW;
}

static SPL_Status Fdcan_WriteData(FDCAN_GlobalTypeDef *can, const FDCAN_DataTiming *d)
{
    uint32_t db = Fdcan_DbtpImage(d);
    uint32_t td = Fdcan_TdcrImage(d);

    can->DBTP = db;
    can->TDCR = td;
    return ((can->DBTP == db) && (can->TDCR == td)) ? SPL_OK : SPL_ERR_HW;
}

SPL_Status FDCAN_SetNominalTiming(FDCAN_GlobalTypeDef *can, const FDCAN_BitTiming *t)
{
    uint32_t cccr;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(t != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(FDCAN_BitTimingValid(FDCAN_PHASE_NOMINAL, t) != 0U, SPL_ERR_PARAM);
    cccr = can->CCCR;
    SPL_REQUIRE((cccr & (FDCAN_CCCR_INIT | FDCAN_CCCR_CCE)) == (FDCAN_CCCR_INIT | FDCAN_CCCR_CCE),
                SPL_ERR_STATE);
    return Fdcan_WriteNominal(can, t);
}

SPL_Status FDCAN_SetDataTiming(FDCAN_GlobalTypeDef *can, const FDCAN_DataTiming *d)
{
    uint32_t cccr;
    uint32_t nbtp;
    uint32_t nom_ticks;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(d != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(Fdcan_DataTimingOk(d) != 0U, SPL_ERR_PARAM);
    cccr = can->CCCR;
    SPL_REQUIRE((cccr & (FDCAN_CCCR_INIT | FDCAN_CCCR_CCE)) == (FDCAN_CCCR_INIT | FDCAN_CCCR_CCE),
                SPL_ERR_STATE);
    nbtp = can->NBTP;
    nom_ticks = (((nbtp >> FDCAN_NBTP_NBRP_Pos) & 0x1FFUL) + 1U) *
                (1U + (((nbtp >> FDCAN_NBTP_NTSEG1_Pos) & 0xFFUL) + 1U) +
                 (((nbtp >> FDCAN_NBTP_NTSEG2_Pos) & 0x7FUL) + 1U));
    SPL_REQUIRE(Fdcan_BitTicks(&d->t) <= nom_ticks, SPL_ERR_STATE); /* data rate >= nominal rate */
    return Fdcan_WriteData(can, d);
}

/* ---- FDCAN_Init ---- */

/* size code whose element has the given word count, 8 when there is none */
static uint32_t Fdcan_CodeOfWords(uint32_t words)
{
    uint32_t code;

    for (code = 0U; code <= FDCAN_DATA_SIZE_CODE_MAX; code++)
    {
        if (FDCAN_ElementWords(code) == words)
        {
            break;
        }
    }
    return code;
}

static uint32_t Fdcan_SectionOk(const FDCAN_RamSection *s, uint32_t max_count, uint32_t expected_start,
                                uint32_t elem_min_words)
{
    uint32_t ok = 1U;

    if ((s->count > max_count) || (s->start_word != expected_start) ||
        ((uint32_t)s->word_count != ((uint32_t)s->count * (uint32_t)s->element_words)) ||
        (s->element_words < elem_min_words))
    {
        ok = 0U;
    }
    return ok;
}

/* 1 when plan is what FDCAN_RamPlan produces: contiguous sections, valid counts, the errata and decision
 * rules, inside the 2560 words. */
static uint32_t Fdcan_PlanOk(const FDCAN_RamPlanEntry *p)
{
    uint32_t next = p->first_word;
    uint32_t ok = 1U;

    if (Fdcan_SectionOk(&p->std_filters, FDCAN_STD_FILTER_MAX, next, 1U) == 0U)
    {
        return 0U;
    }
    next += p->std_filters.word_count;
    if ((Fdcan_SectionOk(&p->ext_filters, FDCAN_EXT_FILTER_MAX, next, 2U) == 0U) ||
        (p->ext_filters.element_words != 2U) || (p->std_filters.element_words != 1U))
    {
        return 0U;
    }
    next += p->ext_filters.word_count;
    if ((Fdcan_SectionOk(&p->rx_fifo0, FDCAN_RX_FIFO_MAX, next, 4U) == 0U) ||
        (Fdcan_CodeOfWords(p->rx_fifo0.element_words) > FDCAN_DATA_SIZE_CODE_MAX))
    {
        return 0U;
    }
    next += p->rx_fifo0.word_count;
    if ((Fdcan_SectionOk(&p->rx_fifo1, FDCAN_RX_FIFO_MAX, next, 4U) == 0U) ||
        (p->rx_fifo1.element_words != p->rx_fifo0.element_words))
    {
        return 0U; /* U-9: equal element sizes of the two FIFOs */
    }
    next += p->rx_fifo1.word_count;
    if ((Fdcan_SectionOk(&p->rx_buffers, FDCAN_RX_BUFFER_MAX, next, 4U) == 0U) ||
        (Fdcan_CodeOfWords(p->rx_buffers.element_words) > FDCAN_DATA_SIZE_CODE_MAX))
    {
        return 0U;
    }
    next += p->rx_buffers.word_count;
    if ((Fdcan_SectionOk(&p->tx_buffers, FDCAN_TX_BUFFER_MAX, next, 4U) == 0U) ||
        (Fdcan_CodeOfWords(p->tx_buffers.element_words) > FDCAN_DATA_SIZE_CODE_MAX))
    {
        return 0U;
    }
    next += p->tx_buffers.word_count;
    if (((uint32_t)p->tx_dedicated + (uint32_t)p->tx_fifo_queue != p->tx_buffers.count) ||
        (p->tx_mode > FDCAN_TX_MODE_QUEUE) || ((p->tx_dedicated != 0U) && (p->tx_fifo_queue != 0U)) ||
        (p->rx_fifo0_wm > p->rx_fifo0.count) || (p->rx_fifo1_wm > p->rx_fifo1.count))
    {
        return 0U; /* errata 2.24.4 and decision U-3 */
    }
    if ((p->total_words != (next - p->first_word)) || (next > FDCAN_RAM_WORDS_TOTAL))
    {
        ok = 0U;
    }
    return ok;
}

static uint32_t Fdcan_CfgOk(const FDCAN_InitTypeDef *c)
{
    uint32_t ok = 1U;

    if ((FDCAN_BitTimingValid(FDCAN_PHASE_NOMINAL, &c->nominal) == 0U) || (c->fd > 1U) ||
        (c->brs > 1U) || ((c->brs != 0U) && (c->fd == 0U)) ||
        (c->nonmatch_std > FDCAN_NONMATCH_FIFO1) || (c->nonmatch_ext > FDCAN_NONMATCH_FIFO1) ||
        (c->reject_remote_std > 1U) || (c->reject_remote_ext > 1U))
    {
        ok = 0U;
    }
    else if ((c->fd != 0U) && ((Fdcan_DataTimingOk(&c->data) == 0U) ||
                               (Fdcan_BitTicks(&c->data.t) > Fdcan_BitTicks(&c->nominal))))
    {
        ok = 0U; /* data bit rate below the nominal one */
    }
    else
    {
        /* all fields valid */
    }
    return ok;
}

/* ranges (start, length in words) of the sections the instance has in its registers; the Rx buffer
 * count is not stored by the hardware, only its start is known (length 0) */
typedef struct
{
    uint32_t start;
    uint32_t len;
} Fdcan_Range;

static uint32_t Fdcan_CapCount(uint32_t v, uint32_t cap)
{
    return (v > cap) ? cap : v;
}

static void Fdcan_RegRanges(const FDCAN_GlobalTypeDef *o, Fdcan_Range r[5])
{
    uint32_t esc = o->RXESC;
    uint32_t tesc = o->TXESC;
    uint32_t w0 = FDCAN_ElementWords(esc & 7U);
    uint32_t w1 = FDCAN_ElementWords((esc >> 4U) & 7U);
    uint32_t wt = FDCAN_ElementWords(tesc & 7U);
    uint32_t txn = Fdcan_CapCount((o->TXBC >> 24U) & 0x3FU, FDCAN_TX_BUFFER_MAX) +
                   Fdcan_CapCount((o->TXBC >> 16U) & 0x3FU, FDCAN_TX_BUFFER_MAX);

    r[0].start = (o->SIDFC >> 2U) & 0x3FFFU;
    r[0].len = Fdcan_CapCount((o->SIDFC >> 16U) & 0xFFU, FDCAN_STD_FILTER_MAX);
    r[1].start = (o->XIDFC >> 2U) & 0x3FFFU;
    r[1].len = 2U * Fdcan_CapCount((o->XIDFC >> 16U) & 0xFFU, FDCAN_EXT_FILTER_MAX);
    r[2].start = (o->RXF0C >> 2U) & 0x3FFFU;
    r[2].len = Fdcan_CapCount((o->RXF0C >> 16U) & 0x7FU, FDCAN_RX_FIFO_MAX) * w0;
    r[3].start = (o->RXF1C >> 2U) & 0x3FFFU;
    r[3].len = Fdcan_CapCount((o->RXF1C >> 16U) & 0x7FU, FDCAN_RX_FIFO_MAX) * w1;
    r[4].start = (o->TXBC >> 2U) & 0x3FFFU;
    r[4].len = txn * wt;
}

static uint32_t Fdcan_Overlap(uint32_t a_start, uint32_t a_len, uint32_t b_start, uint32_t b_len)
{
    uint32_t hit = 0U;

    if ((a_len != 0U) && (b_len != 0U))
    {
        hit = ((a_start < (b_start + b_len)) && (b_start < (a_start + a_len))) ? 1U : 0U;
    }
    return hit;
}

/* 1 when a section of plan overlaps a section the other instance has in its registers */
static uint32_t Fdcan_ClashesWithOther(const FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *p)
{
    Fdcan_Range r[5];
    const FDCAN_RamSection *sec[6];
    uint32_t i;
    uint32_t j;
    uint32_t rxb = (Fdcan_Other(can)->RXBC >> 2U) & 0x3FFFU;

    Fdcan_RegRanges(Fdcan_Other(can), r);
    sec[0] = &p->std_filters;
    sec[1] = &p->ext_filters;
    sec[2] = &p->rx_fifo0;
    sec[3] = &p->rx_fifo1;
    sec[4] = &p->rx_buffers;
    sec[5] = &p->tx_buffers;
    for (i = 0U; i < 6U; i++)
    {
        for (j = 0U; j < 5U; j++)
        {
            if (Fdcan_Overlap(sec[i]->start_word, sec[i]->word_count, r[j].start, r[j].len) != 0U)
            {
                return 1U;
            }
        }
        /* the other instance's Rx buffer start (its count is unknown): inside a section of this plan */
        if ((sec[i]->word_count != 0U) && (rxb >= sec[i]->start_word) &&
            (rxb < ((uint32_t)sec[i]->start_word + sec[i]->word_count)) && (rxb != 0U))
        {
            return 1U;
        }
    }
    return 0U;
}

/* GFC.ANFS / ANFE code of a FDCAN_NONMATCH_* value: REJECT 10, FIFO0 00, FIFO1 01 */
static uint32_t Fdcan_AnfCode(uint32_t nonmatch)
{
    return (nonmatch == FDCAN_NONMATCH_REJECT) ? 2U : (nonmatch - 1U);
}

static uint32_t Fdcan_GfcImage(const FDCAN_InitTypeDef *c)
{
    return (Fdcan_AnfCode(c->nonmatch_std) << FDCAN_GFC_ANFS_Pos) |
           (Fdcan_AnfCode(c->nonmatch_ext) << FDCAN_GFC_ANFE_Pos) |
           ((uint32_t)c->reject_remote_std << 1U) | (uint32_t)c->reject_remote_ext;
}

/* plan registers: SIDFC, XIDFC, RXF0C, RXF1C, RXBC, RXESC, TXBC, TXESC */
static SPL_Status Fdcan_WritePlan(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *p)
{
    uint32_t sidfc = ((uint32_t)p->std_filters.count << 16U) | FDCAN_WORD_ADDR(p->std_filters.start_word);
    uint32_t xidfc = ((uint32_t)p->ext_filters.count << 16U) | FDCAN_WORD_ADDR(p->ext_filters.start_word);
    uint32_t rxf0c = ((uint32_t)p->rx_fifo0_wm << 24U) | ((uint32_t)p->rx_fifo0.count << 16U) |
                     FDCAN_WORD_ADDR(p->rx_fifo0.start_word); /* F0OM = 0: blocking */
    uint32_t rxf1c = ((uint32_t)p->rx_fifo1_wm << 24U) | ((uint32_t)p->rx_fifo1.count << 16U) |
                     FDCAN_WORD_ADDR(p->rx_fifo1.start_word);
    uint32_t rxbc = FDCAN_WORD_ADDR(p->rx_buffers.start_word);
    uint32_t rxesc = Fdcan_CodeOfWords(p->rx_fifo0.element_words) |
                     (Fdcan_CodeOfWords(p->rx_fifo1.element_words) << 4U) |
                     (Fdcan_CodeOfWords(p->rx_buffers.element_words) << 8U);
    uint32_t txbc = ((uint32_t)p->tx_mode << 30U) | ((uint32_t)p->tx_fifo_queue << 24U) |
                    ((uint32_t)p->tx_dedicated << 16U) | FDCAN_WORD_ADDR(p->tx_buffers.start_word);
    uint32_t txesc = Fdcan_CodeOfWords(p->tx_buffers.element_words);

    can->SIDFC = sidfc;
    can->XIDFC = xidfc;
    can->RXF0C = rxf0c;
    can->RXF1C = rxf1c;
    can->RXBC = rxbc;
    can->RXESC = rxesc;
    can->TXBC = txbc;
    can->TXESC = txesc;
    if ((can->SIDFC != sidfc) || (can->XIDFC != xidfc) || (can->RXF0C != rxf0c) ||
        (can->RXF1C != rxf1c) || (can->RXBC != rxbc) || (can->RXESC != rxesc) || (can->TXBC != txbc) ||
        (can->TXESC != txesc))
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

static void Fdcan_ClearRam(const FDCAN_RamPlanEntry *p)
{
    uint32_t w;
    uint32_t end = (uint32_t)p->first_word + p->total_words;

    for (w = p->first_word; w < end; w++)
    {
        *Fdcan_Ram(w) = 0U;
    }
    for (w = 0U; w < p->std_filters.count; w++)
    {
        *Fdcan_Ram((uint32_t)p->std_filters.start_word + w) = FDCAN_SFT_DISABLED;
    }
    /* extended filters: EFEC = 000 (all zero words) disables the element */
}

SPL_Status FDCAN_Init(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan,
                      const FDCAN_InitTypeDef *cfg)
{
    uint32_t cccr;
    SPL_Status st;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((plan != NULL) && (cfg != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(Fdcan_CfgOk(cfg) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Fdcan_PlanOk(plan) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Fdcan_ClashesWithOther(can, plan) == 0U, SPL_ERR_PARAM);
    /* non-matching frames into an Rx FIFO with 0 elements would be lost without a flag (M460-005, WORK_QUEUE Q-007) */
    SPL_REQUIRE(!(((cfg->nonmatch_std == FDCAN_NONMATCH_FIFO0) || (cfg->nonmatch_ext == FDCAN_NONMATCH_FIFO0)) &&
                  (plan->rx_fifo0.count == 0U)),
                SPL_ERR_PARAM);
    SPL_REQUIRE(!(((cfg->nonmatch_std == FDCAN_NONMATCH_FIFO1) || (cfg->nonmatch_ext == FDCAN_NONMATCH_FIFO1)) &&
                  (plan->rx_fifo1.count == 0U)),
                SPL_ERR_PARAM);
    SPL_REQUIRE((RCC->APB1HENR & RCC_APB1HENR_FDCANEN) != 0U, SPL_ERR_STATE);
    cccr = can->CCCR;
    SPL_REQUIRE((cccr & FDCAN_CCCR_INIT) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((FDCAN_CCU->CCFG & FDCAN_CCU_CCFG_BCC) != 0U, SPL_ERR_STATE);
    if (can->ENDN != FDCAN_ENDN_VALUE)
    {
        return SPL_ERR_HW; /* the endian probe does not read 0x87654321 */
    }
    if ((cccr & FDCAN_CCCR_CCE) == 0U)
    {
        if (can->TXBRP != 0U)
        {
            return SPL_BUSY;
        }
        can->CCCR = cccr | FDCAN_CCCR_CCE;
        if ((can->CCCR & FDCAN_CCCR_CCE) == 0U)
        {
            return SPL_ERR_HW;
        }
    }
    cccr = can->CCCR;
    cccr = (cccr & ~FDCAN_CCCR_POLICY) | ((cfg->fd != 0U) ? FDCAN_CCCR_FDOE : 0U) |
           ((cfg->brs != 0U) ? FDCAN_CCCR_BRSE : 0U);
    can->CCCR = cccr; /* INIT and CCE stay set */
    if ((can->CCCR & FDCAN_CCCR_POLICY) != (cccr & FDCAN_CCCR_POLICY))
    {
        return SPL_ERR_HW;
    }
    st = Fdcan_WriteNominal(can, &cfg->nominal);
    if (st != SPL_OK)
    {
        return st;
    }
    if (cfg->fd != 0U)
    {
        st = Fdcan_WriteData(can, &cfg->data);
        if (st != SPL_OK)
        {
            return st;
        }
    }
    can->GFC = Fdcan_GfcImage(cfg);
    can->XIDAM = 0x1FFFFFFFUL;
    if ((can->GFC != Fdcan_GfcImage(cfg)) || (can->XIDAM != 0x1FFFFFFFUL))
    {
        return SPL_ERR_HW;
    }
    st = Fdcan_WritePlan(can, plan);
    if (st != SPL_OK)
    {
        return st;
    }
    Fdcan_ClearRam(plan);
    can->NDAT1 = 0xFFFFFFFFUL; /* write 1 clears: an old new-data bit would lock an Rx buffer */
    can->NDAT2 = 0xFFFFFFFFUL;
    can->IR = 0xFFFFFFFFUL;
    can->IE = 0U;
    can->ILS = 0U;
    can->ILE = 0U;
    can->TXBTIE = 0U;
    can->TXBCIE = 0U;
    return SPL_OK;
}

/* ---- slice B: filters, Rx, Tx (FDCAN-9 .. FDCAN-11) ---- */

#define FDCAN_ID_STD_MAX 0x7FFU
#define FDCAN_ID_EXT_MAX 0x1FFFFFFFU

/* DLC code of a frame length in bytes, 0xFF when the length is none of 0..8, 12, 16, 20, 24, 32, 48, 64 */
static uint32_t Fdcan_DlcOfLen(uint32_t len)
{
    uint32_t dlc = 0xFFU;

    if (len <= 8U)
    {
        dlc = len;
    }
    else if ((len >= 12U) && (len <= 24U) && ((len & 3U) == 0U))
    {
        dlc = 9U + ((len - 12U) >> 2U);
    }
    else if (len == 32U)
    {
        dlc = 13U;
    }
    else if (len == 48U)
    {
        dlc = 14U;
    }
    else if (len == 64U)
    {
        dlc = 15U;
    }
    else
    {
        /* not a frame length */
    }
    return dlc;
}

/* frame length for a DLC code: FD table, or 8 for DLC 9..15 in classic CAN */
static uint32_t Fdcan_LenOfDlc(uint32_t dlc, uint32_t fdf)
{
    static const uint8_t table[16] = {0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 12U, 16U, 20U, 24U, 32U, 48U, 64U};

    return (fdf != 0U) ? (uint32_t)table[dlc & 15U] : ((dlc > 8U) ? 8U : dlc);
}

/* 1 when the register describes the plan section s: start word, element count (cnt_mask 0: the count is
 * not in the register), the element size, and the section lies inside the message RAM */
static uint32_t Fdcan_SecOk(uint32_t reg, uint32_t cnt_pos, uint32_t cnt_mask, const FDCAN_RamSection *s,
                            uint32_t hw_words)
{
    uint32_t ok = 1U;

    if ((((reg >> 2U) & 0x3FFFU) != s->start_word) || (s->element_words != hw_words) ||
        (((uint32_t)s->start_word + ((uint32_t)s->count * hw_words)) > FDCAN_RAM_WORDS_TOTAL))
    {
        ok = 0U;
    }
    else if ((cnt_mask != 0U) && (((reg >> cnt_pos) & cnt_mask) != s->count))
    {
        ok = 0U;
    }
    else
    {
        /* matches */
    }
    return ok;
}

static uint32_t Fdcan_FilterOk(const FDCAN_RamPlanEntry *plan, const FDCAN_Filter *f, uint32_t ext)
{
    uint32_t idmax = (ext != 0U) ? FDCAN_ID_EXT_MAX : FDCAN_ID_STD_MAX;
    uint32_t ok = 1U;

    if (f->type > ((ext != 0U) ? FDCAN_FILTER_RANGE_NOMASK : FDCAN_FILTER_MASK))
    {
        ok = 0U;
    }
    else if ((f->action != FDCAN_FILTER_OFF) && (f->action != FDCAN_FILTER_FIFO0) &&
             (f->action != FDCAN_FILTER_FIFO1) && (f->action != FDCAN_FILTER_REJECT) &&
             (f->action != FDCAN_FILTER_RXBUF))
    {
        ok = 0U;
    }
    else if (f->action == FDCAN_FILTER_OFF)
    {
        /* the element is written disabled: the identifiers are not used */
    }
    else if (f->id1 > idmax)
    {
        ok = 0U;
    }
    else if (f->action == FDCAN_FILTER_RXBUF)
    {
        ok = (f->id2 < plan->rx_buffers.count) ? 1U : 0U; /* id2 = buffer index */
    }
    else if ((f->id2 > idmax) ||
             (((f->type == FDCAN_FILTER_RANGE) || (f->type == FDCAN_FILTER_RANGE_NOMASK)) &&
              (f->id1 > f->id2)) ||
             ((f->action == FDCAN_FILTER_FIFO0) && (plan->rx_fifo0.count == 0U)) ||
             ((f->action == FDCAN_FILTER_FIFO1) && (plan->rx_fifo1.count == 0U)))
    {
        ok = 0U;
    }
    else
    {
        /* valid */
    }
    return ok;
}

static SPL_Status Fdcan_SetFilter(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan, uint32_t index,
                                  const FDCAN_Filter *f, uint32_t ext)
{
    const FDCAN_RamSection *s;
    uint32_t cccr;
    uint32_t reg;
    uint32_t type;
    uint32_t w0;
    uint32_t w1;
    uint32_t base;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((plan != NULL) && (f != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(Fdcan_PlanOk(plan) != 0U, SPL_ERR_PARAM);
    s = (ext != 0U) ? &plan->ext_filters : &plan->std_filters;
    SPL_REQUIRE(index < s->count, SPL_ERR_PARAM);
    SPL_REQUIRE(Fdcan_FilterOk(plan, f, ext) != 0U, SPL_ERR_PARAM);
    cccr = can->CCCR;
    SPL_REQUIRE((cccr & (FDCAN_CCCR_INIT | FDCAN_CCCR_CCE)) == (FDCAN_CCCR_INIT | FDCAN_CCCR_CCE),
                SPL_ERR_STATE);
    reg = (ext != 0U) ? can->XIDFC : can->SIDFC;
    SPL_REQUIRE(Fdcan_SecOk(reg, 16U, 0xFFU, s, (ext != 0U) ? 2U : 1U) != 0U, SPL_ERR_STATE);
    type = (f->action == FDCAN_FILTER_RXBUF) ? FDCAN_FILTER_RANGE : f->type; /* ignored by the hardware */
    base = (uint32_t)s->start_word + (index * (uint32_t)s->element_words);
    if (ext != 0U)
    {
        w0 = (f->action == FDCAN_FILTER_OFF) ? 0U : (((uint32_t)f->action << 29U) | f->id1);
        w1 = (f->action == FDCAN_FILTER_OFF) ? 0U : ((type << 30U) | f->id2);
        *Fdcan_Ram(base) = 0U; /* disable first: no half-updated enabled element */
        *Fdcan_Ram(base + 1U) = w1;
        *Fdcan_Ram(base) = w0;
    }
    else
    {
        w0 = (f->action == FDCAN_FILTER_OFF)
                 ? FDCAN_SFT_DISABLED
                 : ((type << 30U) | ((uint32_t)f->action << 27U) | (f->id1 << 16U) | f->id2);
        *Fdcan_Ram(base) = w0;
    }
    return SPL_OK;
}

SPL_Status FDCAN_SetStdFilter(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan, uint32_t index,
                              const FDCAN_Filter *f)
{
    return Fdcan_SetFilter(can, plan, index, f, 0U);
}

SPL_Status FDCAN_SetExtFilter(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan, uint32_t index,
                              const FDCAN_Filter *f)
{
    return Fdcan_SetFilter(can, plan, index, f, 1U);
}

/* Rx element at word `base` with element_words words into f */
static void Fdcan_DecodeRx(uint32_t base, uint32_t element_words, FDCAN_Frame *f)
{
    uint32_t r0 = *Fdcan_Ram(base);
    uint32_t r1 = *Fdcan_Ram(base + 1U);
    uint32_t cap = (element_words - 2U) * 4U;
    uint32_t len;
    uint32_t i;
    uint32_t word = 0U;

    f->xtd = (uint8_t)((r0 >> 30U) & 1U);
    f->rtr = (uint8_t)((r0 >> 29U) & 1U);
    f->esi = (uint8_t)((r0 >> 31U) & 1U);
    f->id = (f->xtd != 0U) ? (r0 & FDCAN_ID_EXT_MAX) : ((r0 >> 18U) & FDCAN_ID_STD_MAX);
    f->anmf = (uint8_t)((r1 >> 31U) & 1U);
    f->fidx = (uint8_t)((r1 >> 24U) & 0x7FU);
    f->fdf = (uint8_t)((r1 >> 21U) & 1U);
    f->brs = (uint8_t)((r1 >> 20U) & 1U);
    f->mm = 0U;
    f->reserved[0] = 0U;
    f->reserved[1] = 0U;
    len = Fdcan_LenOfDlc((r1 >> 16U) & 0xFU, f->fdf);
    f->len = (uint8_t)len; /* the real frame length */
    f->truncated = 0U;
    if (len > cap)
    {
        len = cap; /* the element stores only its data field size */
        f->truncated = 1U;
    }
    for (i = 0U; i < 64U; i++)
    {
        f->data[i] = 0U;
    }
    if (f->rtr == 0U)
    {
        for (i = 0U; i < len; i++)
        {
            if ((i & 3U) == 0U)
            {
                word = *Fdcan_Ram(base + 2U + (i >> 2U));
            }
            f->data[i] = (uint8_t)(word >> (8U * (i & 3U)));
        }
    }
}

SPL_Status FDCAN_TryRead(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan, uint32_t fifo,
                         FDCAN_Frame *f)
{
    const FDCAN_RamSection *s;
    uint32_t cccr;
    uint32_t words;
    uint32_t rxfs;
    uint32_t fill;
    uint32_t gi;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((plan != NULL) && (f != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(fifo <= 1U, SPL_ERR_PARAM);
    s = (fifo == 0U) ? &plan->rx_fifo0 : &plan->rx_fifo1;
    cccr = can->CCCR;
    SPL_REQUIRE((cccr & FDCAN_CCCR_CCE) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE(s->count != 0U, SPL_ERR_STATE);
    words = FDCAN_ElementWords((can->RXESC >> ((fifo == 0U) ? 0U : 4U)) & 7U);
    SPL_REQUIRE(Fdcan_SecOk((fifo == 0U) ? can->RXF0C : can->RXF1C, 16U, 0x7FU, s, words) != 0U,
                SPL_ERR_STATE);
    rxfs = (fifo == 0U) ? can->RXF0S : can->RXF1S;
    fill = rxfs & 0x7FU;
    if (fill == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    gi = (rxfs >> 8U) & 0x3FU;
    if ((fill > s->count) || (gi >= s->count))
    {
        return SPL_ERR_HW;
    }
    Fdcan_DecodeRx((uint32_t)s->start_word + (gi * words), words, f);
    if (fifo == 0U)
    {
        can->RXF0A = gi;
    }
    else
    {
        can->RXF1A = gi;
    }
    return SPL_OK;
}

SPL_Status FDCAN_TryReadBuffer(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan, uint32_t index,
                               FDCAN_Frame *f)
{
    uint32_t cccr;
    uint32_t words;
    uint32_t bit;
    volatile uint32_t *nd;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((plan != NULL) && (f != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(index < plan->rx_buffers.count, SPL_ERR_PARAM);
    cccr = can->CCCR;
    SPL_REQUIRE((cccr & FDCAN_CCCR_CCE) == 0U, SPL_ERR_STATE);
    words = FDCAN_ElementWords((can->RXESC >> 8U) & 7U);
    SPL_REQUIRE(Fdcan_SecOk(can->RXBC, 0U, 0U, &plan->rx_buffers, words) != 0U, SPL_ERR_STATE);
    nd = (index < 32U) ? &can->NDAT1 : &can->NDAT2;
    bit = 1U << (index & 31U);
    if ((*nd & bit) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    Fdcan_DecodeRx((uint32_t)plan->rx_buffers.start_word + (index * words), words, f);
    *nd = bit; /* write 1 clears the new-data bit (after the read, RM order) */
    return SPL_OK;
}

SPL_Status FDCAN_GetRxFifoStatus(FDCAN_GlobalTypeDef *can, uint32_t fifo, FDCAN_RxFifoStatus *st)
{
    uint32_t v;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((st != NULL) && (fifo <= 1U), SPL_ERR_PARAM);
    v = (fifo == 0U) ? can->RXF0S : can->RXF1S;
    st->fill = (uint8_t)(v & 0x7FU);
    st->get_index = (uint8_t)((v >> 8U) & 0x3FU);
    st->put_index = (uint8_t)((v >> 16U) & 0x3FU);
    st->full = (uint8_t)((v >> 24U) & 1U);
    st->lost = (uint8_t)((v >> 25U) & 1U);
    st->reserved[0] = 0U;
    st->reserved[1] = 0U;
    st->reserved[2] = 0U;
    return SPL_OK;
}

/* PARAM rules of a Tx frame that need no configuration */
static uint32_t Fdcan_FrameOk(const FDCAN_Frame *f)
{
    uint32_t ok = 1U;

    if ((f->xtd > 1U) || (f->rtr > 1U) || (f->fdf > 1U) || (f->brs > 1U) ||
        (f->id > ((f->xtd != 0U) ? FDCAN_ID_EXT_MAX : FDCAN_ID_STD_MAX)) ||
        (Fdcan_DlcOfLen(f->len) == 0xFFU) || ((f->fdf == 0U) && (f->len > 8U)) ||
        ((f->rtr != 0U) && (f->fdf != 0U)) || ((f->brs != 0U) && (f->fdf == 0U)))
    {
        ok = 0U;
    }
    return ok;
}

static uint32_t Fdcan_TxSecOk(const FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *p, uint32_t words)
{
    uint32_t txbc = can->TXBC;
    uint32_t ok = 1U;

    if ((((txbc >> 2U) & 0x3FFFU) != p->tx_buffers.start_word) || (p->tx_buffers.element_words != words) ||
        (((txbc >> 16U) & 0x3FU) != p->tx_dedicated) || (((txbc >> 24U) & 0x3FU) != p->tx_fifo_queue) ||
        (((txbc >> 30U) & 1U) != p->tx_mode) ||
        ((uint32_t)p->tx_buffers.count != ((uint32_t)p->tx_dedicated + (uint32_t)p->tx_fifo_queue)) ||
        (((uint32_t)p->tx_buffers.start_word + ((uint32_t)p->tx_buffers.count * words)) >
         FDCAN_RAM_WORDS_TOTAL))
    {
        ok = 0U;
    }
    return ok;
}

/* 1 when CCCR.MON keeps frames off the bus: MON = 1 without the internal loopback (CCCR.TEST = 1 and
 * TEST.LBCK = 1; the TEST register is only accessible with CCCR.TEST = 1). Hardware finding (NUCLEO-H753ZI,
 * 2026-11-22): the internal loopback needs MON = 1 and does transmit. */
static uint32_t Fdcan_MonBlocks(const FDCAN_GlobalTypeDef *can, uint32_t cccr)
{
    uint32_t loop = (((cccr & FDCAN_CCCR_TEST) != 0U) && ((can->TEST & FDCAN_TEST_LBCK) != 0U)) ? 1U : 0U;

    return (((cccr & FDCAN_CCCR_MON) != 0U) && (loop == 0U)) ? 1U : 0U;
}

SPL_Status FDCAN_TryTransmit(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan,
                             const FDCAN_Frame *f, uint32_t *slot)
{
    uint32_t cccr;
    uint32_t words;
    uint32_t idx = 0U;
    uint32_t t0;
    uint32_t t1;
    uint32_t base;
    uint32_t i;
    uint32_t word;
    uint32_t nd;
    uint32_t free_mask;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((plan != NULL) && (f != NULL) && (slot != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(Fdcan_FrameOk(f) != 0U, SPL_ERR_PARAM);
    cccr = can->CCCR;
    SPL_REQUIRE((cccr & FDCAN_CCCR_INIT) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE(Fdcan_MonBlocks(can, cccr) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((f->fdf == 0U) || ((cccr & FDCAN_CCCR_FDOE) != 0U), SPL_ERR_STATE);
    SPL_REQUIRE((f->brs == 0U) || ((cccr & FDCAN_CCCR_BRSE) != 0U), SPL_ERR_STATE);
    SPL_REQUIRE(plan->tx_buffers.count != 0U, SPL_ERR_STATE);
    words = FDCAN_ElementWords(can->TXESC & 7U);
    SPL_REQUIRE(Fdcan_TxSecOk(can, plan, words) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((uint32_t)f->len <= ((words - 2U) * 4U), SPL_ERR_PARAM);
    if (can->TXBAR != 0U)
    {
        return SPL_BUSY;
    }
    nd = plan->tx_dedicated;
    if (nd != 0U)
    {
        free_mask = ~can->TXBRP & ((nd >= 32U) ? 0xFFFFFFFFU : ((1U << nd) - 1U));
        if (free_mask == 0U)
        {
            return SPL_WOULD_BLOCK;
        }
        while ((free_mask & (1U << idx)) == 0U)
        {
            idx++;
        }
    }
    else
    {
        uint32_t txfqs = can->TXFQS;

        if ((txfqs & FDCAN_TXFQS_TFQF) != 0U)
        {
            return SPL_WOULD_BLOCK;
        }
        idx = (txfqs >> FDCAN_TXFQS_TFQPI_Pos) & 0x1FU;
        if (idx >= plan->tx_fifo_queue)
        {
            return SPL_ERR_HW;
        }
    }
    t0 = (f->xtd != 0U) ? (f->id | (1U << 30U)) : (f->id << 18U);
    t0 |= (f->rtr != 0U) ? (1U << 29U) : 0U;
    t1 = ((uint32_t)f->mm << 24U) | ((uint32_t)f->fdf << 21U) | ((uint32_t)f->brs << 20U) |
         (Fdcan_DlcOfLen(f->len) << 16U);
    base = (uint32_t)plan->tx_buffers.start_word + (idx * words);
    *Fdcan_Ram(base) = t0;
    *Fdcan_Ram(base + 1U) = t1;
    if (f->rtr == 0U)
    {
        for (i = 0U; i < f->len; i += 4U)
        {
            word = (uint32_t)f->data[i];
            word |= ((i + 1U) < f->len) ? ((uint32_t)f->data[i + 1U] << 8U) : 0U;
            word |= ((i + 2U) < f->len) ? ((uint32_t)f->data[i + 2U] << 16U) : 0U;
            word |= ((i + 3U) < f->len) ? ((uint32_t)f->data[i + 3U] << 24U) : 0U;
            *Fdcan_Ram(base + 2U + (i >> 2U)) = word;
        }
    }
    __DMB();
    can->TXBAR = 1U << idx;
    *slot = idx;
    return SPL_OK;
}

SPL_Status FDCAN_GetTxStatus(FDCAN_GlobalTypeDef *can, FDCAN_TxStatus *st)
{
    uint32_t q;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(st != NULL, SPL_ERR_PARAM);
    st->pending = can->TXBRP;
    st->done = can->TXBTO;
    st->cancelled = can->TXBCF;
    q = can->TXFQS;
    st->fifo_free = (uint8_t)(q & 0x3FU);
    st->fifo_full = (uint8_t)((q >> FDCAN_TXFQS_TFQF_Pos) & 1U);
    st->get_index = (uint8_t)((q >> FDCAN_TXFQS_TFGI_Pos) & 0x1FU);
    st->put_index = (uint8_t)((q >> FDCAN_TXFQS_TFQPI_Pos) & 0x1FU);
    return SPL_OK;
}

SPL_Status FDCAN_AbortTx(FDCAN_GlobalTypeDef *can, uint32_t mask)
{
    uint32_t cccr;
    uint32_t txbc;
    uint32_t n;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(mask != 0U, SPL_ERR_PARAM);
    cccr = can->CCCR;
    SPL_REQUIRE((cccr & FDCAN_CCCR_CCE) == 0U, SPL_ERR_STATE);
    txbc = can->TXBC;
    n = ((txbc >> 16U) & 0x3FU) + ((txbc >> 24U) & 0x3FU);
    SPL_REQUIRE((n >= 32U) || ((mask >> n) == 0U), SPL_ERR_STATE);
    can->TXBCR = mask;
    return SPL_OK;
}

/* ---- slice C: flags, interrupts, errors, bus-off, test modes (FDCAN-15 .. FDCAN-20) ---- */

#define FDCAN_ERR_FLAGS                                                                            \
    (FDCAN_FLAG_BO | FDCAN_FLAG_EW | FDCAN_FLAG_EP | FDCAN_FLAG_PEA | FDCAN_FLAG_PED |              \
     FDCAN_FLAG_ARA | FDCAN_FLAG_MRAF | FDCAN_FLAG_WDI)

SPL_Status FDCAN_GetFlags(FDCAN_GlobalTypeDef *can, uint32_t *flags)
{
    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = can->IR;
    return SPL_OK;
}

SPL_Status FDCAN_ClearFlags(FDCAN_GlobalTypeDef *can, uint32_t mask)
{
    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((mask != 0U) && ((mask & ~FDCAN_FLAG_ALL) == 0U), SPL_ERR_PARAM);
    can->IR = mask;
    (void)can->IR; /* METHOD 1.7: the clear has reached the peripheral before return */
    return SPL_OK;
}

SPL_Status FDCAN_ITConfig(FDCAN_GlobalTypeDef *can, uint32_t sources, uint32_t line, uint32_t enable)
{
    uint32_t ie;
    uint32_t ils;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((sources != 0U) && ((sources & ~FDCAN_FLAG_ALL) == 0U), SPL_ERR_PARAM);
    SPL_REQUIRE((line <= 1U) && (enable <= 1U), SPL_ERR_PARAM);
    SPL_REQUIRE((enable == 0U) || (((can->ILE >> line) & 1U) != 0U), SPL_ERR_STATE);
    ie = (can->IE & ~sources) | ((enable != 0U) ? sources : 0U);
    ils = (can->ILS & ~sources) | ((line != 0U) ? sources : 0U);
    if (enable != 0U)
    {
        can->ILS = ils; /* route first, then enable */
        can->IE = ie;
    }
    else
    {
        can->IE = ie; /* disable first, then route */
        can->ILS = ils;
    }
    if ((sources & FDCAN_FLAG_TC) != 0U)
    {
        can->TXBTIE = (enable != 0U) ? 0xFFFFFFFFU : 0U;
    }
    if ((sources & FDCAN_FLAG_TCF) != 0U)
    {
        can->TXBCIE = (enable != 0U) ? 0xFFFFFFFFU : 0U;
    }
    if ((can->IE != ie) || (can->ILS != ils))
    {
        return SPL_ERR_HW;
    }
    return SPL_OK;
}

SPL_Status FDCAN_GetErrorStatus(FDCAN_GlobalTypeDef *can, FDCAN_ErrorStatus *st)
{
    uint32_t psr;
    uint32_t ecr;
    uint32_t ir;
    uint32_t cccr;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(st != NULL, SPL_ERR_PARAM);
    psr = can->PSR; /* one read each: PSR / ECR reads have side effects */
    ecr = can->ECR;
    ir = can->IR;
    cccr = can->CCCR;
    st->tec = (uint8_t)(ecr & 0xFFU);
    st->rec = (uint8_t)((ecr >> FDCAN_ECR_REC_Pos) & 0x7FU);
    st->rp = (uint8_t)((ecr >> FDCAN_ECR_RP_Pos) & 1U);
    st->cel = (uint8_t)((ecr >> FDCAN_ECR_CEL_Pos) & 0xFFU);
    st->lec = (uint8_t)(psr & 7U);
    st->act = (uint8_t)((psr >> FDCAN_PSR_ACT_Pos) & 3U);
    st->ep = (uint8_t)((psr >> FDCAN_PSR_EP_Pos) & 1U);
    st->ew = (uint8_t)((psr >> FDCAN_PSR_EW_Pos) & 1U);
    st->bo = (uint8_t)((psr >> FDCAN_PSR_BO_Pos) & 1U);
    st->dlec = (uint8_t)((psr >> FDCAN_PSR_DLEC_Pos) & 7U);
    st->resi = (uint8_t)((psr >> FDCAN_PSR_RESI_Pos) & 1U);
    st->rbrs = (uint8_t)((psr >> FDCAN_PSR_RBRS_Pos) & 1U);
    st->redl = (uint8_t)((psr >> FDCAN_PSR_REDL_Pos) & 1U);
    st->pxe = (uint8_t)((psr >> FDCAN_PSR_PXE_Pos) & 1U);
    st->tdcv = (uint8_t)((psr >> FDCAN_PSR_TDCV_Pos) & 0x7FU);
    st->restricted = (uint8_t)(((cccr & FDCAN_CCCR_ASM) != 0U) ? 1U : 0U);
    st->flags = ir & FDCAN_ERR_FLAGS;
    return SPL_OK;
}

SPL_Status FDCAN_RecoverBusOff(FDCAN_GlobalTypeDef *can)
{
    uint32_t psr;
    uint32_t cccr;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    psr = can->PSR;
    SPL_REQUIRE((psr & FDCAN_PSR_BO) != 0U, SPL_ERR_STATE);
    cccr = can->CCCR;
    if ((cccr & FDCAN_CCCR_INIT) == 0U)
    {
        return SPL_OK; /* recovery already requested */
    }
    can->CCCR = cccr & ~FDCAN_CCCR_INIT; /* never CCE: it would clear TXBRP / TXBTO / TXBCF */
    return SPL_OK;
}

SPL_Status FDCAN_SetTestMode(FDCAN_GlobalTypeDef *can, uint32_t mode)
{
    uint32_t cccr;
    uint32_t want;

    SPL_REQUIRE(Fdcan_Valid(can) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(mode <= FDCAN_TEST_EXTERNAL_LOOPBACK, SPL_ERR_PARAM);
    cccr = can->CCCR;
    SPL_REQUIRE((cccr & (FDCAN_CCCR_INIT | FDCAN_CCCR_CCE)) == (FDCAN_CCCR_INIT | FDCAN_CCCR_CCE),
                SPL_ERR_STATE);
    want = cccr & ~(FDCAN_CCCR_TEST | FDCAN_CCCR_MON);
    if (mode == FDCAN_TEST_MONITORING)
    {
        want |= FDCAN_CCCR_MON;
    }
    else if (mode == FDCAN_TEST_INTERNAL_LOOPBACK)
    {
        want |= FDCAN_CCCR_TEST | FDCAN_CCCR_MON;
    }
    else if (mode == FDCAN_TEST_EXTERNAL_LOOPBACK)
    {
        want |= FDCAN_CCCR_TEST;
    }
    else
    {
        /* NORMAL: TEST and MON stay cleared (the hardware resets TEST with CCCR.TEST) */
    }
    can->CCCR = want;
    if ((can->CCCR & (FDCAN_CCCR_TEST | FDCAN_CCCR_MON)) != (want & (FDCAN_CCCR_TEST | FDCAN_CCCR_MON)))
    {
        return SPL_ERR_HW;
    }
    if ((mode == FDCAN_TEST_INTERNAL_LOOPBACK) || (mode == FDCAN_TEST_EXTERNAL_LOOPBACK))
    {
        can->TEST = FDCAN_TEST_LBCK; /* writable only with CCCR.TEST = 1 */
        if ((can->TEST & FDCAN_TEST_LBCK) == 0U)
        {
            return SPL_ERR_HW;
        }
    }
    return SPL_OK;
}
