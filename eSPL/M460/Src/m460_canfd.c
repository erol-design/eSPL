/* CAN FD driver, see Inc/m460_canfd.h and Docs/v0.1_CANFD_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_canfd.h"
#include "m460_priv.h"

#define CANFD_COUNT 4U
#define CANFD_RAM_OFFSET 0x200U /* message RAM in the window of the instance */
#define CANFD_INSTANCE_STRIDE 0x4000U
#define CANFD_HEADER_WORDS 2U
#define CANFD_CONFIG_MODE (CANFD_CCCR_INIT_Msk | CANFD_CCCR_CCE_Msk)
#define CANFD_STOPPED (CANFD_CCCR_INIT_Msk | CANFD_CCCR_CSA_Msk)
#define CANFD_NO_TRANSMISSION (CANFD_CCCR_INIT_Msk | CANFD_CCCR_ASM_Msk | CANFD_CCCR_CSR_Msk)
#define CANFD_IR_DEFINED 0x3FCFFFFFU /* CANFD_IR without its reserved bits 31, 30, 21, 20 */
#define CANFD_TDC_PRESCALER_MAX 2U   /* DBTP.DBRP 0..1 when TDC = 1 (TRM DBTP); offset <= 66 */

/* Element header bits (TRM 6.38.5, message RAM). */
#define CANFD_W0_PASSIVE (1UL << 31)
#define CANFD_W0_EXTENDED (1UL << 30)
#define CANFD_W0_REMOTE (1UL << 29)
#define CANFD_W0_STD_POS 18U
#define CANFD_W1_NO_MATCH (1UL << 31)
#define CANFD_W1_FILTER_POS 24U
#define CANFD_W1_FD (1UL << 21)
#define CANFD_W1_BRS (1UL << 20)
#define CANFD_W1_DLC_POS 16U

static const uint8_t s_lengths[16] = {0U, 1U,  2U,  3U,  4U,  5U,  6U,  7U,
                                      8U, 12U, 16U, 20U, 24U, 32U, 48U, 64U};

/* 0..3, or CANFD_COUNT for a wrong pointer. */
static uint32_t CANFD_Index(const CANFD_T *canfd)
{
    uint32_t n;

    for (n = 0U; n < CANFD_COUNT; n++)
    {
        if ((uintptr_t)canfd == (CANFD0_BASE + (n * CANFD_INSTANCE_STRIDE)))
        {
            break;
        }
    }
    return n;
}

/* SPL_OK; PARAM: not a CANFD instance; STATE: its module clock is off. */
static SPL_Status CANFD_Check(const CANFD_T *canfd)
{
    uint32_t n = CANFD_Index(canfd);

    if (n >= CANFD_COUNT)
    {
        return SPL_ERR_PARAM;
    }
    return ((CLK->AHBCLK1 & (CLK_AHBCLK1_CANFD0CKEN_Msk << n)) != 0U) ? SPL_OK : SPL_ERR_STATE;
}

/* 1 when the kernel clock comes from HXT (0), or from PLL/2 (1) while the PLL runs from HXT
 * (CLK_PLLCTL.PLLSRC = 0); 0 for HCLK (2), HIRC (3) and a PLL on HIRC. The PLL source can change
 * after CLK_KernelClockConfig (CLK_StopPLL, CLK_StartPLL), so it is read here again. */
static uint32_t CANFD_CrystalClock(const CANFD_T *canfd)
{
    uint32_t select =
        (CLK->CLKSEL0 >> (CLK_CLKSEL0_CANFD0SEL_Pos + (2U * CANFD_Index(canfd)))) & 3U;
    uint32_t pllOnHxt = ((CLK->PLLCTL & CLK_PLLCTL_PLLSRC_Msk) == 0U) ? 1U : 0U;

    return ((select == 0U) || ((select == 1U) && (pllOnHxt != 0U))) ? 1U : 0U;
}

static volatile uint32_t *CANFD_Ram(CANFD_T *canfd, uint32_t byteOffset)
{
    return (volatile uint32_t *)((uintptr_t)canfd + CANFD_RAM_OFFSET + byteOffset);
}

/* Length code of a byte count, 16 when no frame can carry it. */
static uint32_t CANFD_LengthCode(uint32_t bytes)
{
    uint32_t code;

    for (code = 0U; code < 16U; code++)
    {
        if (s_lengths[code] == bytes)
        {
            break;
        }
    }
    return code;
}

static uint32_t CANFD_TimingValid(const CANFD_TimingTypeDef *t, uint32_t phase)
{
    uint32_t data = (phase == CANFD_PHASE_DATA) ? 1U : 0U;
    uint32_t low = (data != 0U) ? 1U : 2U;
    uint32_t valid = 1U;

    if ((t->prescaler < 1U) || (t->prescaler > ((data != 0U) ? 32U : 512U)) ||
        (t->segment1 < low) || (t->segment1 > ((data != 0U) ? 32U : 256U)) || (t->segment2 < low) ||
        (t->segment2 > ((data != 0U) ? 16U : 128U)) || (t->jumpWidth < 1U) ||
        (t->jumpWidth > t->segment2))
    {
        valid = 0U;
    }
    return valid;
}

/* Secondary sample point = data sample point, in kernel clocks (ERR_CL_M46X_096, 159). */
static uint32_t CANFD_DelayOffset(const CANFD_TimingTypeDef *data)
{
    return data->prescaler * (1U + data->segment1);
}

static uint32_t CANFD_ConfigValid(const CANFD_InitTypeDef *cfg)
{
    uint32_t element = CANFD_HEADER_WORDS + ((uint32_t)cfg->dataBytes / 4U);
    uint32_t words = cfg->standardFilters + (2U * (uint32_t)cfg->extendedFilters) +
                     (element * ((uint32_t)cfg->rxFifo0 + cfg->rxFifo1 + cfg->txFifo));
    uint32_t valid = 1U;

    if ((cfg->mode > CANFD_MODE_LOOPBACK_EXTERNAL) || (cfg->fdEnable > 1U) ||
        (cfg->bitRateSwitch > cfg->fdEnable) || (cfg->delayCompensation > cfg->bitRateSwitch) ||
        (cfg->autoRetransmit > 1U) || (cfg->dataBytes < 8U) ||
        (CANFD_LengthCode(cfg->dataBytes) > 15U) ||
        (cfg->standardFilters > CANFD_STD_FILTERS_MAX) ||
        (cfg->extendedFilters > CANFD_EXT_FILTERS_MAX) || (cfg->rxFifo0 > CANFD_RX_ELEMENTS_MAX) ||
        (cfg->rxFifo1 > CANFD_RX_ELEMENTS_MAX) || (cfg->txFifo == 0U) ||
        (cfg->txFifo > CANFD_TX_ELEMENTS_MAX) || (cfg->noMatch > CANFD_NO_MATCH_REJECT) ||
        (cfg->rejectRemote > 1U) || (cfg->timeStampPrescaler > 16U) ||
        ((cfg->noMatch == CANFD_NO_MATCH_FIFO0) && (cfg->rxFifo0 == 0U)) ||
        ((cfg->noMatch == CANFD_NO_MATCH_FIFO1) && (cfg->rxFifo1 == 0U)) ||
        ((cfg->interrupts & ~CANFD_FLAGS_ALL) != 0U) || (words > CANFD_RAM_WORDS) ||
        (CANFD_TimingValid(&cfg->nominal, CANFD_PHASE_NOMINAL) == 0U))
    {
        valid = 0U;
    }
    if (cfg->bitRateSwitch != 0U)
    {
        if ((CANFD_TimingValid(&cfg->data, CANFD_PHASE_DATA) == 0U) ||
            ((cfg->delayCompensation != 0U) && (cfg->data.prescaler > CANFD_TDC_PRESCALER_MAX)))
        {
            valid = 0U;
        }
    }
    return valid;
}

static uint32_t CANFD_ControlBits(const CANFD_InitTypeDef *cfg)
{
    uint32_t bits = CANFD_CONFIG_MODE;

    bits |= (cfg->fdEnable != 0U) ? CANFD_CCCR_FDOE_Msk : 0U;
    bits |= (cfg->bitRateSwitch != 0U) ? CANFD_CCCR_BRSE_Msk : 0U;
    bits |= (cfg->autoRetransmit == 0U) ? CANFD_CCCR_DAR_Msk : 0U;
    bits |= (cfg->mode >= CANFD_MODE_LOOPBACK_INTERNAL) ? CANFD_CCCR_TEST_Msk : 0U;
    bits |= ((cfg->mode == CANFD_MODE_MONITOR) || (cfg->mode == CANFD_MODE_LOOPBACK_INTERNAL))
                ? CANFD_CCCR_MON_Msk
                : 0U;
    return bits;
}

static uint32_t CANFD_NominalBits(const CANFD_TimingTypeDef *t)
{
    return ((t->jumpWidth - 1U) << CANFD_NBTP_NSJW_Pos) |
           ((t->prescaler - 1U) << CANFD_NBTP_NBRP_Pos) |
           ((t->segment1 - 1U) << CANFD_NBTP_NTSEG1_Pos) | (t->segment2 - 1U);
}

static uint32_t CANFD_DataBits(const CANFD_TimingTypeDef *t)
{
    return ((t->prescaler - 1U) << CANFD_DBTP_DBRP_Pos) |
           ((t->segment1 - 1U) << CANFD_DBTP_DTSEG1_Pos) |
           ((t->segment2 - 1U) << CANFD_DBTP_DTSEG2_Pos) | (t->jumpWidth - 1U);
}

/* Message RAM layout: standard filters, extended filters, FIFO 0, FIFO 1, transmit FIFO. */
/* 1 when the message RAM layout written by CANFD_WriteLayout reads back (masked fields). */
static uint32_t CANFD_LayoutTaken(const CANFD_T *canfd, const CANFD_InitTypeDef *cfg)
{
    uint32_t code = CANFD_LengthCode(cfg->dataBytes) - 8U;
    uint32_t element = 4U * (CANFD_HEADER_WORDS + ((uint32_t)cfg->dataBytes / 4U));
    uint32_t extended = 4U * (uint32_t)cfg->standardFilters;
    uint32_t fifo0 = extended + (8U * (uint32_t)cfg->extendedFilters);
    uint32_t fifo1 = fifo0 + (element * cfg->rxFifo0);
    uint32_t transmit = fifo1 + (element * cfg->rxFifo1);
    uint32_t taken = 1U;

    if (((canfd->SIDFC & CANFD_SIDFC_LSS_Msk) >> CANFD_SIDFC_LSS_Pos) != cfg->standardFilters)
    {
        taken = 0U;
    }
    if ((canfd->XIDFC & (CANFD_XIDFC_LSE_Msk | CANFD_XIDFC_FLESA_Msk)) !=
        (((uint32_t)cfg->extendedFilters << CANFD_XIDFC_LSE_Pos) | extended))
    {
        taken = 0U;
    }
    if (((canfd->RXF0C & (CANFD_RXF0C_F0S_Msk | CANFD_RXF0C_F0SA_Msk)) !=
         (((uint32_t)cfg->rxFifo0 << CANFD_RXF0C_F0S_Pos) | fifo0)) ||
        ((canfd->RXF1C & (CANFD_RXF1C_F1S_Msk | CANFD_RXF1C_F1SA_Msk)) !=
         (((uint32_t)cfg->rxFifo1 << CANFD_RXF1C_F1S_Pos) | fifo1)))
    {
        taken = 0U;
    }
    if (((canfd->RXESC & (CANFD_RXESC_F0DS_Msk | CANFD_RXESC_F1DS_Msk)) !=
         ((code << CANFD_RXESC_F1DS_Pos) | code)) ||
        ((canfd->TXESC & CANFD_TXESC_TBDS_Msk) != code) ||
        ((canfd->TXBC & (CANFD_TXBC_TFQS_Msk | CANFD_TXBC_TBSA_Msk)) !=
         (((uint32_t)cfg->txFifo << CANFD_TXBC_TFQS_Pos) | transmit)))
    {
        taken = 0U;
    }
    return taken;
}

static void CANFD_WriteLayout(CANFD_T *canfd, const CANFD_InitTypeDef *cfg)
{
    uint32_t code = CANFD_LengthCode(cfg->dataBytes) - 8U;
    uint32_t element = 4U * (CANFD_HEADER_WORDS + ((uint32_t)cfg->dataBytes / 4U));
    uint32_t extended = 4U * (uint32_t)cfg->standardFilters;
    uint32_t fifo0 = extended + (8U * (uint32_t)cfg->extendedFilters);
    uint32_t fifo1 = fifo0 + (element * cfg->rxFifo0);
    uint32_t transmit = fifo1 + (element * cfg->rxFifo1);
    uint32_t n;

    canfd->SIDFC = (uint32_t)cfg->standardFilters << CANFD_SIDFC_LSS_Pos;
    canfd->XIDFC = ((uint32_t)cfg->extendedFilters << CANFD_XIDFC_LSE_Pos) | extended;
    canfd->RXF0C = ((uint32_t)cfg->rxFifo0 << CANFD_RXF0C_F0S_Pos) | fifo0;
    canfd->RXF1C = ((uint32_t)cfg->rxFifo1 << CANFD_RXF1C_F1S_Pos) | fifo1;
    canfd->RXESC = (code << CANFD_RXESC_F1DS_Pos) | code;
    canfd->TXBC = ((uint32_t)cfg->txFifo << CANFD_TXBC_TFQS_Pos) | transmit;
    canfd->TXESC = code;
    for (n = 0U; n < fifo0; n += 4U)
    {
        *CANFD_Ram(canfd, n) = 0U; /* filter element off */
    }
}

/* 1 after a good CANFD_Init. Interrupt line 0 is enabled by it alone; unlike the configuration the
 * line enable can also be cleared when the controller did not enter the configuration mode. */
static uint32_t CANFD_IsConfigured(const CANFD_T *canfd)
{
    return canfd->ILE & CANFD_ILE_ENT0_Msk;
}

SPL_Status CANFD_StructInit(CANFD_InitTypeDef *cfg)
{
    static const CANFD_TimingTypeDef none = {0U, 0U, 0U, 0U};

    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->nominal = none;
    cfg->data = none;
    cfg->mode = CANFD_MODE_NORMAL;
    cfg->fdEnable = 0U;
    cfg->bitRateSwitch = 0U;
    cfg->delayCompensation = 0U;
    cfg->autoRetransmit = 1U;
    cfg->dataBytes = 8U;
    cfg->standardFilters = 0U;
    cfg->extendedFilters = 0U;
    cfg->rxFifo0 = 8U;
    cfg->rxFifo1 = 0U;
    cfg->txFifo = 8U;
    cfg->noMatch = CANFD_NO_MATCH_FIFO0;
    cfg->rejectRemote = 0U;
    cfg->timeStampPrescaler = 0U;
    cfg->interrupts = 0U;
    return SPL_OK;
}

/* Segment 1 nearest to the sample point for this many quanta, inside the limits of the phase;
 * 0 when no segment 1 fits. */
static uint32_t CANFD_NearestSegment1(uint32_t quanta, uint32_t samplePermille, uint32_t phase)
{
    uint32_t data = (phase == CANFD_PHASE_DATA) ? 1U : 0U;
    uint32_t low = (data != 0U) ? 1U : 2U;
    uint32_t segment2Max = (data != 0U) ? 16U : 128U;
    uint32_t first = low;
    uint32_t last = (data != 0U) ? 32U : 256U;
    uint32_t segment1 = (((quanta * samplePermille) + 500U) / 1000U) - 1U;

    if ((quanta - 1U) > segment2Max)
    {
        first = (first > (quanta - 1U - segment2Max)) ? first : (quanta - 1U - segment2Max);
    }
    last = (last < (quanta - 1U - low)) ? last : (quanta - 1U - low);
    if (first > last)
    {
        return 0U;
    }
    segment1 = (segment1 < first) ? first : segment1;
    return (segment1 > last) ? last : segment1;
}

SPL_Status CANFD_CalcTiming(uint32_t clockHz, uint32_t bitRate, uint32_t samplePermille,
                            uint32_t phase, CANFD_TimingTypeDef *timing)
{
    CANFD_TimingTypeDef t;
    CANFD_TimingTypeDef best = {0U, 0U, 0U, 0U};
    uint32_t bestError = 0U;
    uint32_t bestQuanta = 1U;
    uint32_t quanta;
    uint32_t clocks;
    uint32_t error;

    SPL_REQUIRE(timing != NULL, SPL_ERR_PARAM);
    if ((bitRate == 0U) || (phase > CANFD_PHASE_DATA) || (samplePermille < 500U) ||
        (samplePermille > 900U))
    {
        return SPL_ERR_PARAM; /* division by zero, or a sample point no bus uses */
    }
    if ((clockHz % bitRate) != 0U)
    {
        return SPL_ERR_PARAM; /* the bit rate would not be exact */
    }
    clocks = clockHz / bitRate;
    for (t.prescaler = 1U; t.prescaler <= 512U; t.prescaler++)
    {
        quanta = clocks / t.prescaler;
        if (((clocks % t.prescaler) == 0U) && (quanta >= 4U) && (quanta <= 385U))
        {
            t.segment1 = CANFD_NearestSegment1(quanta, samplePermille, phase);
            t.segment2 = quanta - 1U - t.segment1;
            /* nominal: NSJW should be smaller than NTSEG2 (TRM CANFD_NBTP); segment2 >= 2 there */
            t.jumpWidth = (phase == CANFD_PHASE_DATA) ? t.segment2 : (t.segment2 - 1U);
            /* distance of the sample point, in 1/1000 of a quantum count */
            error = ((1U + t.segment1) * 1000U > (samplePermille * quanta))
                        ? (((1U + t.segment1) * 1000U) - (samplePermille * quanta))
                        : ((samplePermille * quanta) - ((1U + t.segment1) * 1000U));
            if ((t.segment1 != 0U) && (CANFD_TimingValid(&t, phase) != 0U) &&
                ((best.prescaler == 0U) ||
                 (((uint64_t)error * bestQuanta) < ((uint64_t)bestError * quanta))))
            {
                best = t; /* nearer sample point; an equal one keeps the smaller prescaler */
                bestError = error;
                bestQuanta = quanta;
            }
        }
    }
    if (best.prescaler == 0U)
    {
        return SPL_ERR_PARAM;
    }
    *timing = best;
    return SPL_OK;
}

SPL_Status CANFD_Init(CANFD_T *canfd, const CANFD_InitTypeDef *cfg)
{
    uint32_t control;
    uint32_t nominal;
    uint32_t data = 0U;
    uint32_t delay = 0U;

    M460_REQUIRE_OK(CANFD_Check(canfd));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    if (CANFD_ConfigValid(cfg) == 0U)
    {
        return SPL_ERR_PARAM; /* field overflow or message RAM overflow */
    }
    if (CANFD_CrystalClock(canfd) == 0U)
    {
        return SPL_ERR_STATE; /* RC oscillator or HCLK: not accurate enough for CAN */
    }
    if (((canfd->CCCR & (CANFD_CCCR_INIT_Msk | CANFD_CCCR_ASM_Msk)) == 0U) && (canfd->TXBRP != 0U))
    {
        return SPL_ERR_STATE; /* on the bus: frames accepted by CANFD_Transmit would be lost */
    }
    if ((canfd->CCCR & CANFD_CCCR_INIT_Msk) == 0U)
    {
        canfd->CCCR = CANFD_CCCR_INIT_Msk;
    }
    if ((canfd->CCCR & CANFD_CCCR_INIT_Msk) == 0U)
    {
        return SPL_BUSY; /* clock domain crossing of INIT */
    }
    control = CANFD_ControlBits(cfg);
    nominal = CANFD_NominalBits(&cfg->nominal);
    if (cfg->bitRateSwitch != 0U)
    {
        data = CANFD_DataBits(&cfg->data);
        if (cfg->delayCompensation != 0U)
        {
            data |= CANFD_DBTP_TDC_Msk;
            delay = (CANFD_DelayOffset(&cfg->data) << CANFD_TDCR_TDCO_Pos) |
                    (CANFD_DelayOffset(&cfg->data) + 1U);
        }
    }
    canfd->CCCR = CANFD_CONFIG_MODE; /* opens the protected registers, empties the FIFOs */
    canfd->CCCR = control;
    canfd->TEST = (cfg->mode >= CANFD_MODE_LOOPBACK_INTERNAL) ? CANFD_TEST_LBCK_Msk : 0U;
    canfd->NBTP = nominal;
    canfd->DBTP = data;
    canfd->TDCR = delay;
    canfd->TSCC = (cfg->timeStampPrescaler == 0U)
                      ? 0U
                      : ((((uint32_t)cfg->timeStampPrescaler - 1U) << CANFD_TSCC_TCP_Pos) | 1U);
    canfd->GFC = ((uint32_t)cfg->noMatch << CANFD_GFC_ANFS_Pos) |
                 ((uint32_t)cfg->noMatch << CANFD_GFC_ANFE_Pos) |
                 ((cfg->rejectRemote != 0U) ? (CANFD_GFC_RRFS_Msk | CANFD_GFC_RRFE_Msk) : 0U);
    canfd->XIDAM = CANFD_EXT_ID_MAX;
    CANFD_WriteLayout(canfd, cfg);
    canfd->TXBTIE = 0xFFFFFFFFU; /* the flags TX_DONE and TX_CANCELLED need them */
    canfd->TXBCIE = 0xFFFFFFFFU;
    canfd->IR = CANFD_IR_DEFINED; /* write-1-to-clear: all old events */
    canfd->ILS = 0U;
    canfd->IE = cfg->interrupts;
    if ((canfd->CCCR != control) || (canfd->NBTP != nominal) || (canfd->DBTP != data) ||
        (CANFD_LayoutTaken(canfd, cfg) == 0U))
    {
        canfd->IE = 0U;
        canfd->ILE = 0U; /* not configured: a wrong bit rate would disturb the bus */
        if ((canfd->CCCR & CANFD_CCCR_INIT_Msk) == 0U)
        {
            canfd->CCCR = CANFD_CCCR_INIT_Msk; /* off the bus again */
        }
        return SPL_ERR_HW; /* configuration not taken */
    }
    canfd->ILE = CANFD_ILE_ENT0_Msk; /* the mark of a good configuration: last */
    return SPL_OK;
}

SPL_Status CANFD_SetFilter(CANFD_T *canfd, uint32_t index, const CANFD_FilterTypeDef *filter)
{
    uint32_t count;
    uint32_t limit;
    uint32_t start;
    volatile uint32_t *element;

    M460_REQUIRE_OK(CANFD_Check(canfd));
    SPL_REQUIRE(filter != NULL, SPL_ERR_PARAM);
    if (CANFD_IsConfigured(canfd) == 0U)
    {
        return SPL_ERR_STATE; /* no good CANFD_Init: no filter list */
    }
    if (filter->extended != 0U)
    {
        count = (canfd->XIDFC & CANFD_XIDFC_LSE_Msk) >> CANFD_XIDFC_LSE_Pos;
        start = canfd->XIDFC & CANFD_XIDFC_FLESA_Msk;
        limit = CANFD_EXT_ID_MAX;
    }
    else
    {
        count = (canfd->SIDFC & CANFD_SIDFC_LSS_Msk) >> CANFD_SIDFC_LSS_Pos;
        start = canfd->SIDFC & CANFD_SIDFC_FLSSA_Msk;
        limit = CANFD_STD_ID_MAX;
    }
    if ((index >= count) || (filter->id1 > limit) || (filter->id2 > limit) ||
        (filter->kind > CANFD_FILTER_MASK) || (filter->target > CANFD_FILTER_REJECT))
    {
        return SPL_ERR_PARAM; /* would reach the FIFO elements, or other fields */
    }
    if (((filter->target == CANFD_FILTER_TO_FIFO0) &&
         ((canfd->RXF0C & CANFD_RXF0C_F0S_Msk) == 0U)) ||
        ((filter->target == CANFD_FILTER_TO_FIFO1) && ((canfd->RXF1C & CANFD_RXF1C_F1S_Msk) == 0U)))
    {
        return SPL_ERR_PARAM; /* a FIFO without elements: the frames would be lost unseen */
    }
    if ((canfd->CCCR & CANFD_CCCR_INIT_Msk) == 0U)
    {
        return SPL_ERR_STATE; /* on the bus: a half written element would match wrong ids */
    }
    if (filter->extended != 0U)
    {
        element = CANFD_Ram(canfd, start + (index * 8U));
        element[0] = ((uint32_t)filter->target << 29) | filter->id1;
        element[1] = ((uint32_t)filter->kind << 30) | filter->id2;
    }
    else
    {
        element = CANFD_Ram(canfd, start + (index * 4U));
        element[0] = ((uint32_t)filter->kind << 30) | ((uint32_t)filter->target << 27) |
                     (filter->id1 << 16) | filter->id2;
    }
    return SPL_OK;
}

SPL_Status CANFD_Start(CANFD_T *canfd)
{
    M460_REQUIRE_OK(CANFD_Check(canfd));
    if (CANFD_IsConfigured(canfd) == 0U)
    {
        return SPL_ERR_STATE; /* no good CANFD_Init */
    }
    if ((canfd->CCCR & (CANFD_CCCR_INIT_Msk | CANFD_CCCR_CSR_Msk)) != 0U)
    {
        canfd->CCCR &= ~(CANFD_CONFIG_MODE | CANFD_CCCR_CSR_Msk);
    }
    return ((canfd->CCCR & CANFD_STOPPED) != 0U) ? SPL_BUSY : SPL_OK;
}

SPL_Status CANFD_Stop(CANFD_T *canfd)
{
    M460_REQUIRE_OK(CANFD_Check(canfd));
    if ((canfd->CCCR & CANFD_CCCR_CSR_Msk) == 0U)
    {
        canfd->CCCR |= CANFD_CCCR_CSR_Msk; /* clock stop request: ends in INIT = 1 at bus idle */
        if (((canfd->PSR & CANFD_PSR_BO_Msk) != 0U) && ((canfd->CCCR & CANFD_CCCR_INIT_Msk) == 0U))
        {
            /* bus-off set INIT between the read and the write: the stale 0 would start the
             * recovery sequence by itself; set it again (CCL-2 rerun, CAN-10) */
            canfd->CCCR |= CANFD_CCCR_INIT_Msk;
        }
    }
    return ((canfd->CCCR & CANFD_STOPPED) == CANFD_STOPPED) ? SPL_OK : SPL_BUSY;
}

SPL_Status CANFD_Transmit(CANFD_T *canfd, const CANFD_MessageTypeDef *message)
{
    volatile uint32_t *element;
    uint32_t control;
    uint32_t status;
    uint32_t code;
    uint32_t room;
    uint32_t put;
    uint32_t n;

    M460_REQUIRE_OK(CANFD_Check(canfd));
    SPL_REQUIRE(message != NULL, SPL_ERR_PARAM);
    control = canfd->CCCR;
    if ((CANFD_IsConfigured(canfd) == 0U) || ((control & CANFD_NO_TRANSMISSION) != 0U) ||
        ((control & (CANFD_CCCR_MON_Msk | CANFD_CCCR_TEST_Msk)) == CANFD_CCCR_MON_Msk))
    {
        return SPL_ERR_STATE; /* stopped, stopping, bus-off, restricted or only listening: the frame
                                 would wait in the RAM and be lost with it. Before the frame is
                                 judged by a configuration that is not there */
    }
    code = CANFD_LengthCode(message->length);
    room = s_lengths[(canfd->TXESC & CANFD_TXESC_TBDS_Msk) + 8U];
    if ((message->id > ((message->extended != 0U) ? CANFD_EXT_ID_MAX : CANFD_STD_ID_MAX)) ||
        (code > 15U) || (message->length > ((message->fd != 0U) ? room : 8U)) ||
        ((message->remote != 0U) && (message->fd != 0U)) ||
        ((message->fd != 0U) && ((control & CANFD_CCCR_FDOE_Msk) == 0U)) ||
        ((message->bitRateSwitch != 0U) &&
         ((message->fd == 0U) || ((control & CANFD_CCCR_BRSE_Msk) == 0U))))
    {
        return SPL_ERR_PARAM; /* another frame than the caller described would be sent */
    }
    status = canfd->TXFQS;
    if ((status & CANFD_TXFQS_TFQF_Msk) != 0U)
    {
        return SPL_BUSY; /* FIFO full */
    }
    put = (status & CANFD_TXFQS_TFQPI_Msk) >> CANFD_TXFQS_TFQPI_Pos;
    element = CANFD_Ram(canfd, (canfd->TXBC & CANFD_TXBC_TBSA_Msk) + (put * (8U + room)));
    element[0] = ((message->extended != 0U) ? (CANFD_W0_EXTENDED | message->id)
                                            : (message->id << CANFD_W0_STD_POS)) |
                 ((message->remote != 0U) ? CANFD_W0_REMOTE : 0U);
    element[1] = (code << CANFD_W1_DLC_POS) | ((message->fd != 0U) ? CANFD_W1_FD : 0U) |
                 ((message->bitRateSwitch != 0U) ? CANFD_W1_BRS : 0U);
    /* The message RAM takes whole words only (ERR_CL_M46X_224). A remote frame has no data; the
     * bytes of the last word past length are 0, not read from the caller. */
    for (n = 0U; (message->remote == 0U) && (n < message->length); n += 4U)
    {
        uint32_t word = 0U;
        uint32_t k;

        for (k = 0U; (k < 4U) && ((n + k) < message->length); k++)
        {
            word |= (uint32_t)message->data[n + k] << (8U * k);
        }
        element[CANFD_HEADER_WORDS + (n / 4U)] = word;
    }
    __DMB(); /* element complete before the request */
    canfd->TXBAR = 1U << put;
    return SPL_OK;
}

SPL_Status CANFD_AbortTransmit(CANFD_T *canfd)
{
    M460_REQUIRE_OK(CANFD_Check(canfd));
    if ((canfd->CCCR & CANFD_CCCR_CCE_Msk) != 0U)
    {
        return SPL_ERR_STATE; /* configuration mode: no request exists, TXBCR is locked */
    }
    canfd->TXBCR = canfd->TXBRP;
    return SPL_OK;
}

SPL_Status CANFD_GetTxPending(CANFD_T *canfd, uint32_t *pending)
{
    M460_REQUIRE_OK(CANFD_Check(canfd));
    SPL_REQUIRE(pending != NULL, SPL_ERR_PARAM);
    *pending = canfd->TXBRP;
    return SPL_OK;
}

SPL_Status CANFD_Receive(CANFD_T *canfd, uint32_t fifo, CANFD_MessageTypeDef *message)
{
    volatile const uint32_t *element;
    uint32_t state;
    uint32_t start;
    uint32_t room;
    uint32_t get;
    uint32_t word;
    uint32_t length;
    uint32_t n;

    M460_REQUIRE_OK(CANFD_Check(canfd));
    SPL_REQUIRE(message != NULL, SPL_ERR_PARAM);
    if (fifo > 1U)
    {
        return SPL_ERR_PARAM; /* no such FIFO */
    }
    state = (fifo == 0U) ? canfd->RXF0S : canfd->RXF1S; /* same fields in both */
    start = ((fifo == 0U) ? canfd->RXF0C : canfd->RXF1C) & CANFD_RXF0C_F0SA_Msk;
    if ((state & CANFD_RXF0S_F0FL_Msk) == 0U)
    {
        return SPL_BUSY; /* FIFO empty */
    }
    get = (state & CANFD_RXF0S_F0GI_Msk) >> CANFD_RXF0S_F0GI_Pos;
    room = s_lengths[(canfd->RXESC & CANFD_RXESC_F0DS_Msk) + 8U];
    element = CANFD_Ram(canfd, start + (get * (8U + room)));
    word = element[0];
    message->extended = ((word & CANFD_W0_EXTENDED) != 0U) ? 1U : 0U;
    message->id = (message->extended != 0U) ? (word & CANFD_EXT_ID_MAX)
                                            : ((word >> CANFD_W0_STD_POS) & CANFD_STD_ID_MAX);
    message->remote = ((word & CANFD_W0_REMOTE) != 0U) ? 1U : 0U;
    message->errorPassive = (uint8_t)(((word & CANFD_W0_PASSIVE) != 0U) ? 1U : 0U);
    word = element[1];
    message->fd = ((word & CANFD_W1_FD) != 0U) ? 1U : 0U;
    message->bitRateSwitch = ((word & CANFD_W1_BRS) != 0U) ? 1U : 0U;
    message->matched = ((word & CANFD_W1_NO_MATCH) == 0U) ? 1U : 0U;
    message->filterIndex = (uint8_t)((word >> CANFD_W1_FILTER_POS) & 0x7FU);
    message->timeStamp = (uint16_t)(word & 0xFFFFU);
    length = s_lengths[(word >> CANFD_W1_DLC_POS) & 15U];
    if ((message->fd == 0U) && (length > 8U))
    {
        length = 8U; /* classic frame: codes 9..15 mean 8 bytes */
    }
    message->truncated = (length > room) ? 1U : 0U;
    length = (length > room) ? room : length;
    message->length = (uint8_t)length;
    if (message->remote != 0U)
    {
        length = 0U; /* a remote frame has a length code but no data */
    }
    for (n = 0U; n < length; n++)
    {
        message->data[n] = (uint8_t)(element[CANFD_HEADER_WORDS + (n / 4U)] >> (8U * (n % 4U)));
    }
    __DMB(); /* element read before it is given back */
    if (fifo == 0U)
    {
        canfd->RXF0A = get;
    }
    else
    {
        canfd->RXF1A = get;
    }
    return SPL_OK;
}

SPL_Status CANFD_ReadFlags(CANFD_T *canfd, uint32_t *flags)
{
    M460_REQUIRE_OK(CANFD_Check(canfd));
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = canfd->IR & CANFD_FLAGS_ALL;
    return SPL_OK;
}

SPL_Status CANFD_ClearFlags(CANFD_T *canfd, uint32_t flags)
{
    M460_REQUIRE_OK(CANFD_Check(canfd));
    if ((flags == 0U) || ((flags & ~CANFD_FLAGS_ALL) != 0U))
    {
        return SPL_ERR_PARAM; /* nothing would happen, or reserved bits */
    }
    canfd->IR = flags; /* write-1-to-clear: direct write */
    (void)canfd->IR;   /* read-back: the clear has reached the register (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status CANFD_ReadErrorState(CANFD_T *canfd, CANFD_ErrorStateTypeDef *state)
{
    uint32_t psr;
    uint32_t ecr;

    M460_REQUIRE_OK(CANFD_Check(canfd));
    SPL_REQUIRE(state != NULL, SPL_ERR_PARAM);
    psr = canfd->PSR; /* one read each: reading restarts the error codes */
    ecr = canfd->ECR;
    state->busOff = ((psr & CANFD_PSR_BO_Msk) != 0U) ? 1U : 0U;
    state->errorPassive = ((psr & CANFD_PSR_EP_Msk) != 0U) ? 1U : 0U;
    state->warning = ((psr & CANFD_PSR_EW_Msk) != 0U) ? 1U : 0U;
    state->lastError = (uint8_t)(psr & CANFD_PSR_LEC_Msk);
    state->lastDataError = (uint8_t)((psr & CANFD_PSR_DLEC_Msk) >> CANFD_PSR_DLEC_Pos);
    state->transmitErrors = (uint8_t)(ecr & CANFD_ECR_TEC_Msk);
    state->receiveErrors = (uint8_t)((ecr & CANFD_ECR_REC_Msk) >> CANFD_ECR_REC_Pos);
    state->delayMeasured = (uint8_t)((psr & CANFD_PSR_TDCV_Msk) >> CANFD_PSR_TDCV_Pos);
    return SPL_OK;
}
