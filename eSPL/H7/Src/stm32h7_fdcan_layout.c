/* FDCAN message RAM layout and bit timing calculators (Docs/v0.6_FDCAN_CONTRACT.md FDCAN-1, FDCAN-3).
 * Pure computation: no register or message RAM access, no static mutable state. Every check is a plain
 * return (the results feed register writes), so behaviour is the same at every SPL_CHECK_LEVEL. */
#define SPL_LIBRARY_BUILD 1
#include <stddef.h>
#include "stm32h7_fdcan_layout.h"

/* Data bytes per size code (RXESC / TXESC encoding, RM0433 56.5.33, 56.5.36). */
static const uint8_t fdcan_data_bytes[8] = {8U, 12U, 16U, 20U, 24U, 32U, 48U, 64U};

/* A 64 byte element is 2 + 16 = 18 words: the largest element must fit the 16 bit word fields. */
_Static_assert(FDCAN_RAM_WORDS_TOTAL <= 0xFFFFU, "plan words must fit 16 bit fields");

uint32_t FDCAN_DataBytes(uint32_t size_code)
{
    return (size_code <= FDCAN_DATA_SIZE_CODE_MAX) ? (uint32_t)fdcan_data_bytes[size_code] : 0U;
}

uint32_t FDCAN_ElementWords(uint32_t size_code)
{
    uint32_t bytes = FDCAN_DataBytes(size_code);

    return (bytes == 0U) ? 0U : (2U + (bytes / 4U));
}

/* 1 when every field of cfg is inside its limit and the combinations are allowed. */
static uint32_t Fdcan_ConfigValid(const FDCAN_RamConfig *c)
{
    uint32_t ok = 1U;

    if ((c->std_filters > FDCAN_STD_FILTER_MAX) || (c->ext_filters > FDCAN_EXT_FILTER_MAX) ||
        (c->rx_fifo0_count > FDCAN_RX_FIFO_MAX) || (c->rx_fifo1_count > FDCAN_RX_FIFO_MAX) ||
        (c->rx_buffers > FDCAN_RX_BUFFER_MAX))
    {
        ok = 0U;
    }
    else if (((uint32_t)c->tx_buffers + (uint32_t)c->tx_fifo_queue) > FDCAN_TX_BUFFER_MAX)
    {
        ok = 0U;
    }
    else if ((c->rx_fifo0_wm > c->rx_fifo0_count) || (c->rx_fifo1_wm > c->rx_fifo1_count))
    {
        ok = 0U;
    }
    else if ((c->rx_fifo0_size > FDCAN_DATA_SIZE_CODE_MAX) ||
             (c->rx_fifo1_size > FDCAN_DATA_SIZE_CODE_MAX) ||
             (c->rx_buffer_size > FDCAN_DATA_SIZE_CODE_MAX) ||
             (c->tx_size > FDCAN_DATA_SIZE_CODE_MAX) || (c->tx_mode > FDCAN_TX_MODE_QUEUE))
    {
        ok = 0U;
    }
    else if (c->rx_fifo0_size != c->rx_fifo1_size)
    {
        ok = 0U; /* U-9: equal until HW-175 (RXESC F0DS / F1DS labels) is closed */
    }
    else if ((c->tx_buffers != 0U) && (c->tx_fifo_queue != 0U))
    {
        ok = 0U; /* errata ES0392 2.24.4 (FIFO) and decision U-3 (queue) */
    }
    else
    {
        /* all fields inside their limits */
    }
    return ok;
}

static void Fdcan_Section(FDCAN_RamSection *s, uint32_t *next, uint32_t count, uint32_t words)
{
    s->start_word = (uint16_t)*next;
    s->count = (uint16_t)count;
    s->element_words = (uint16_t)words;
    s->word_count = (uint16_t)(count * words);
    *next += count * words;
}

/* Places the sections of one valid request from first; *total gets the used words. */
static void Fdcan_Place(const FDCAN_RamConfig *c, uint32_t first, FDCAN_RamPlanEntry *e)
{
    uint32_t next = first;

    Fdcan_Section(&e->std_filters, &next, c->std_filters, 1U);
    Fdcan_Section(&e->ext_filters, &next, c->ext_filters, 2U);
    Fdcan_Section(&e->rx_fifo0, &next, c->rx_fifo0_count, FDCAN_ElementWords(c->rx_fifo0_size));
    Fdcan_Section(&e->rx_fifo1, &next, c->rx_fifo1_count, FDCAN_ElementWords(c->rx_fifo1_size));
    Fdcan_Section(&e->rx_buffers, &next, c->rx_buffers, FDCAN_ElementWords(c->rx_buffer_size));
    Fdcan_Section(&e->tx_buffers, &next, (uint32_t)c->tx_buffers + (uint32_t)c->tx_fifo_queue,
                  FDCAN_ElementWords(c->tx_size));
    e->tx_dedicated = c->tx_buffers;
    e->tx_fifo_queue = c->tx_fifo_queue;
    e->rx_fifo0_wm = c->rx_fifo0_wm;
    e->rx_fifo1_wm = c->rx_fifo1_wm;
    e->tx_mode = c->tx_mode;
    e->reserved[0] = 0U;
    e->reserved[1] = 0U;
    e->reserved[2] = 0U;
    e->first_word = (uint16_t)first;
    e->total_words = (uint16_t)(next - first);
}

/* Words a valid request needs (same arithmetic as Fdcan_Place, no output). */
static uint32_t Fdcan_Words(const FDCAN_RamConfig *c)
{
    return (uint32_t)c->std_filters + (2U * (uint32_t)c->ext_filters) +
           ((uint32_t)c->rx_fifo0_count * FDCAN_ElementWords(c->rx_fifo0_size)) +
           ((uint32_t)c->rx_fifo1_count * FDCAN_ElementWords(c->rx_fifo1_size)) +
           ((uint32_t)c->rx_buffers * FDCAN_ElementWords(c->rx_buffer_size)) +
           (((uint32_t)c->tx_buffers + (uint32_t)c->tx_fifo_queue) *
            FDCAN_ElementWords(c->tx_size));
}

SPL_Status FDCAN_RamPlan(const FDCAN_RamConfig *cfg1, const FDCAN_RamConfig *cfg2,
                         FDCAN_RamPlanEntry *plan1, FDCAN_RamPlanEntry *plan2)
{
    FDCAN_RamPlanEntry e1;
    FDCAN_RamPlanEntry e2;
    uint32_t w1;
    uint32_t w2 = 0U;

    if ((cfg1 == NULL) || (plan1 == NULL) || (plan2 == NULL))
    {
        return SPL_ERR_PARAM;
    }
    if (Fdcan_ConfigValid(cfg1) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    if ((cfg2 != NULL) && (Fdcan_ConfigValid(cfg2) == 0U))
    {
        return SPL_ERR_PARAM;
    }
    w1 = Fdcan_Words(cfg1);
    if (cfg2 != NULL)
    {
        w2 = Fdcan_Words(cfg2);
    }
    if ((w1 + w2) > FDCAN_RAM_WORDS_TOTAL)
    {
        return SPL_ERR_PARAM;
    }
    Fdcan_Place(cfg1, 0U, &e1);
    if (cfg2 != NULL)
    {
        Fdcan_Place(cfg2, w1, &e2);
    }
    else
    {
        FDCAN_RamConfig none = {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};

        Fdcan_Place(&none, w1, &e2); /* zero counts, first_word = end of FDCAN1 */
    }
    *plan1 = e1;
    *plan2 = e2;
    return SPL_OK;
}

SPL_Status FDCAN_RamPlanDefault(FDCAN_RamConfig *cfg)
{
    if (cfg == NULL)
    {
        return SPL_ERR_PARAM;
    }
    cfg->std_filters = 16U;
    cfg->ext_filters = 8U;
    cfg->rx_fifo0_count = 16U;
    cfg->rx_fifo1_count = 8U;
    cfg->rx_fifo0_wm = 0U;
    cfg->rx_fifo1_wm = 0U;
    cfg->rx_buffers = 0U;
    cfg->tx_buffers = 0U;
    cfg->tx_fifo_queue = 8U;
    cfg->tx_mode = FDCAN_TX_MODE_QUEUE;
    cfg->rx_fifo0_size = (uint8_t)FDCAN_DATA_SIZE_CODE_MAX;
    cfg->rx_fifo1_size = (uint8_t)FDCAN_DATA_SIZE_CODE_MAX;
    cfg->rx_buffer_size = (uint8_t)FDCAN_DATA_SIZE_CODE_MAX;
    cfg->tx_size = (uint8_t)FDCAN_DATA_SIZE_CODE_MAX;
    cfg->reserved = 0U;
    return SPL_OK;
}

/* ---- bit timing ---- */

#define FDCAN_NOM_PRESC_MAX 512U
#define FDCAN_NOM_SEG1_MAX 256U
#define FDCAN_NOM_SEG2_MIN 2U /* NSJW < NTSEG2 */
#define FDCAN_NOM_SEG2_MAX 128U
#define FDCAN_NOM_TQ_MIN 4U
#define FDCAN_NOM_TQ_MAX 81U /* RM text (HW-181) */
#define FDCAN_DAT_PRESC_MAX 32U
#define FDCAN_DAT_SEG1_MAX 32U
#define FDCAN_DAT_SEG2_MIN 1U
#define FDCAN_DAT_SEG2_MAX 16U
#define FDCAN_DAT_TQ_MIN 4U
#define FDCAN_DAT_TQ_MAX 49U /* 1 + 32 + 16 */
#define FDCAN_SJW_PREFERRED 4U

uint32_t FDCAN_BitTimingValid(uint32_t phase, const FDCAN_BitTiming *t)
{
    uint32_t tq;
    uint32_t ok = 1U;

    if ((t == NULL) || (phase > FDCAN_PHASE_DATA))
    {
        return 0U;
    }
    tq = 1U + (uint32_t)t->seg1 + (uint32_t)t->seg2;
    if (phase == FDCAN_PHASE_NOMINAL)
    {
        if ((t->prescaler < 1U) || (t->prescaler > FDCAN_NOM_PRESC_MAX) || (t->seg1 < 1U) ||
            (t->seg1 > FDCAN_NOM_SEG1_MAX) || (t->seg2 < FDCAN_NOM_SEG2_MIN) ||
            (t->seg2 > FDCAN_NOM_SEG2_MAX) || (t->sjw < 1U) || (t->sjw >= t->seg2) ||
            (tq < FDCAN_NOM_TQ_MIN) || (tq > FDCAN_NOM_TQ_MAX))
        {
            ok = 0U;
        }
    }
    else
    {
        if ((t->prescaler < 1U) || (t->prescaler > FDCAN_DAT_PRESC_MAX) || (t->seg1 < 1U) ||
            (t->seg1 > FDCAN_DAT_SEG1_MAX) || (t->seg2 < FDCAN_DAT_SEG2_MIN) ||
            (t->seg2 > FDCAN_DAT_SEG2_MAX) || (t->sjw < 1U) || (t->sjw > t->seg2) ||
            (tq < FDCAN_DAT_TQ_MIN) || (tq > FDCAN_DAT_TQ_MAX))
        {
            ok = 0U;
        }
    }
    return ok;
}

/* Segments of a bit of n time quanta with the sample point nearest to permille that fits the segment limits of the
 * phase: the rounded split is moved into the limits of seg2 and then of seg1 (M460-001 propagation, WORK_QUEUE Q-007;
 * before, a data bit of 34..49 tq with a late sample point got seg1 > 32 and the bit length was dropped although a
 * valid split existed). The result is checked by FDCAN_BitTimingValid. */
static void Fdcan_Segments(uint32_t phase, uint32_t n, uint32_t permille, FDCAN_BitTiming *t)
{
    uint32_t seg2_min = (phase == FDCAN_PHASE_NOMINAL) ? FDCAN_NOM_SEG2_MIN : FDCAN_DAT_SEG2_MIN;
    uint32_t seg2_max = (phase == FDCAN_PHASE_NOMINAL) ? FDCAN_NOM_SEG2_MAX : FDCAN_DAT_SEG2_MAX;
    uint32_t seg1_max = (phase == FDCAN_PHASE_NOMINAL) ? FDCAN_NOM_SEG1_MAX : FDCAN_DAT_SEG1_MAX;
    uint32_t before = (((n * permille) + 500U) / 1000U); /* tq up to and including seg1 */
    uint32_t seg2;
    uint32_t sjw;

    if (before >= n)
    {
        before = n - 1U;
    }
    seg2 = n - before;
    if (seg2 < seg2_min)
    {
        seg2 = seg2_min;
    }
    if (seg2 > seg2_max)
    {
        seg2 = seg2_max;
    }
    if ((n - 1U - seg2) > seg1_max)
    {
        seg2 = n - 1U - seg1_max; /* n <= 1 + seg1_max + seg2_max: seg2 stays within its maximum */
    }
    t->seg2 = (uint16_t)seg2;
    t->seg1 = (uint16_t)(n - 1U - seg2);
    sjw = (phase == FDCAN_PHASE_NOMINAL) ? (seg2 - 1U) : seg2;
    t->sjw = (uint16_t)((sjw > FDCAN_SJW_PREFERRED) ? FDCAN_SJW_PREFERRED : sjw);
}

SPL_Status FDCAN_CalcBitTiming(uint32_t tq_hz, uint32_t bitrate, uint32_t sample_point_permille,
                               uint32_t phase, FDCAN_BitTiming *out, uint32_t *actual_bitrate)
{
    uint32_t n_max;
    uint32_t n_min;
    uint32_t presc_max;
    uint32_t n;
    FDCAN_BitTiming best = {0U, 0U, 0U, 0U};
    uint32_t best_err = 0U;
    uint32_t best_n = 1U;

    if ((out == NULL) || (phase > FDCAN_PHASE_DATA) || (tq_hz == 0U) || (bitrate == 0U) ||
        (sample_point_permille < 500U) || (sample_point_permille > 950U))
    {
        return SPL_ERR_PARAM;
    }
    n_max = (phase == FDCAN_PHASE_NOMINAL) ? FDCAN_NOM_TQ_MAX : FDCAN_DAT_TQ_MAX;
    n_min = (phase == FDCAN_PHASE_NOMINAL) ? FDCAN_NOM_TQ_MIN : FDCAN_DAT_TQ_MIN;
    presc_max = (phase == FDCAN_PHASE_NOMINAL) ? FDCAN_NOM_PRESC_MAX : FDCAN_DAT_PRESC_MAX;
    /* Every exact bit length is tried; the nearest sample point wins (M460-001 propagation, WORK_QUEUE Q-007), an equal
     * one keeps the longer bit time (smaller prescaler, found first). */
    for (n = n_max; n >= n_min; n--)
    {
        uint64_t denom = (uint64_t)bitrate * (uint64_t)n;

        if ((((uint64_t)tq_hz) % denom) == 0U)
        {
            uint64_t presc = ((uint64_t)tq_hz) / denom;

            if ((presc >= 1U) && (presc <= presc_max))
            {
                FDCAN_BitTiming t;
                uint32_t at;
                uint32_t want;
                uint32_t err;

                t.prescaler = (uint16_t)presc;
                Fdcan_Segments(phase, n, sample_point_permille, &t);
                /* distance of the sample point in 1/1000 tq: |(1 + seg1) x 1000 - permille x n| (both below 2^17) */
                at = (1U + (uint32_t)t.seg1) * 1000U;
                want = sample_point_permille * n;
                err = (at > want) ? (at - want) : (want - at);
                if ((FDCAN_BitTimingValid(phase, &t) != 0U) &&
                    ((best.prescaler == 0U) || ((err * best_n) < (best_err * n))))
                {
                    best = t;
                    best_err = err;
                    best_n = n;
                }
            }
        }
    }
    if (best.prescaler == 0U)
    {
        return SPL_ERR_PARAM;
    }
    *out = best;
    if (actual_bitrate != NULL)
    {
        *actual_bitrate = (uint32_t)(((uint64_t)tq_hz) /
                                     ((uint64_t)best.prescaler * (1U + (uint64_t)best.seg1 + (uint64_t)best.seg2)));
    }
    return SPL_OK;
}
