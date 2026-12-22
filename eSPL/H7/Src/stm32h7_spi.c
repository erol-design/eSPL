/* SPI driver, SPI mode (Docs/v0.4_SPI_CONTRACT.md). No static state, no waits.
 *
 * Port source (METHOD section 8): none for the register logic. The H7 SPI IP (RM0433 section 50:
 * CFG1 / CFG2, FIFO, TSIZE, CSTART, EOT) differs from the G4 one; only the API naming and the
 * validation / result split follow eSPL G4 (SPI) and the H7 USART driver. Every `#if defined(...)`
 * instance guard of the G4 file was dropped: H743 CMSIS defines SPI1..SPI6 and the list is checked
 * with IS_SPI_ALL_INSTANCE / IS_SPI_HIGHEND_INSTANCE (contract "Port koruma listesi"). */
/* Library unit: spl_check.h link guard reference is produced here too (CHECK_LEVEL.md 3.2). */
#define SPL_LIBRARY_BUILD 1
#include "stm32h7_spi.h"
#include <stddef.h>

/* 16-bit TXDR / RXDR access (D-06: the access width sets the number of bytes in the FIFO). CMSIS
 * declares both as uint32_t; *(uint16_t *)&s->TXDR gives -Wstrict-aliasing on Arm GCC -O2 (an
 * intermediate uintptr_t cast is not enough, GCC tracks the object). The address is built as an
 * integer from base + offsetof, as eSPL G4 SPI_DR16: same access, no warning. 8-bit access
 * (character type) is not affected and is unchanged. */
#define SPI_REG16(s, reg) (*(volatile uint16_t *)((uintptr_t)(s) + offsetof(SPI_TypeDef, reg)))

#define SPI_BITS_MIN 4U
#define SPI_FTHLV_MAX 16U
#define SPI_TSIZE_MAX 0xFFFFU
#define SPI_CRCSIZE_DEFAULT 7U /* CRCSIZE code 00111 = 8 bits (ES0392 2.22.5) */
/* CR1 bits that act when written 1 (CSTART rs, CSUSP w, IOLOCK rs): never written back (KSM-34). */
#define SPI_CR1_TRIGGERS (SPI_CR1_CSTART | SPI_CR1_CSUSP | SPI_CR1_IOLOCK)
#define SPI_IER_SPE0_BAD (SPI_IER_TXPIE | SPI_IER_EOTIE) /* ES0392 2.22.4 */
#define SPI_RX_PENDING (SPI_SR_RXP | SPI_SR_RXWNE | SPI_SR_RXPLVL)
#define SPI_RX_ERRORS (SPI_SR_OVR | SPI_SR_CRCE)
#define SPI_ALL_ERRORS (SPI_SR_OVR | SPI_SR_UDR | SPI_SR_CRCE)
#define SPI_INIT_OPTIONS_MASTER_ONLY (SPI_OPT_SSOM | SPI_OPT_MASRX | SPI_OPT_AFCNTR)

/* IFCR bit k clears SR bit k (RM0433 50.11.7); the helper writes IFCR with SR bit positions. */
typedef char
    spi_ifcr_matches_sr[((SPI_IFCR_EOTC == SPI_SR_EOT) && (SPI_IFCR_TXTFC == SPI_SR_TXTF) &&
                         (SPI_IFCR_UDRC == SPI_SR_UDR) && (SPI_IFCR_OVRC == SPI_SR_OVR) &&
                         (SPI_IFCR_CRCEC == SPI_SR_CRCE) && (SPI_IFCR_MODFC == SPI_SR_MODF) &&
                         (SPI_IFCR_TSERFC == SPI_SR_TSERF) && (SPI_IFCR_SUSPC == SPI_SR_SUSP))
                            ? 1
                            : -1];

static uint32_t Spi_Valid(const SPI_TypeDef *s)
{
    return ((s != (const SPI_TypeDef *)0) && IS_SPI_ALL_INSTANCE(s)) ? 1U : 0U;
}

/* Largest frame / CRC size of the instance (RM0433 Table 422). */
static uint32_t Spi_MaxBits(const SPI_TypeDef *s)
{
    return (IS_SPI_HIGHEND_INSTANCE(s)) ? 32U : 16U;
}

/* FIFO size in bytes (RM0433 Table 422). */
static uint32_t Spi_FifoBytes(const SPI_TypeDef *s)
{
    return (IS_SPI_HIGHEND_INSTANCE(s)) ? 16U : 8U;
}

/* Frame size in bits from a CFG1 image. */
static uint32_t Spi_Bits(uint32_t cfg1)
{
    return ((cfg1 & SPI_CFG1_DSIZE) >> SPI_CFG1_DSIZE_Pos) + 1U;
}

/* Polynomial length: most significant set bit + 1 (0 for 0). */
static uint32_t Spi_PolyLen(uint32_t poly)
{
    uint32_t n = 0U;
    uint32_t v = poly;

    while (v != 0U)
    {
        n++;
        v >>= 1U;
    }
    return n;
}

static uint32_t Spi_Comm(uint32_t cfg2)
{
    return (cfg2 & SPI_CFG2_COMM) >> SPI_CFG2_COMM_Pos;
}

/* 1 when the transmitter direction is open (full duplex, simplex TX, half duplex with HDDIR). */
static uint32_t Spi_TxOpen(uint32_t cfg2, uint32_t cr1)
{
    const uint32_t comm = Spi_Comm(cfg2);

    if ((comm == SPI_COMM_FULL_DUPLEX) || (comm == SPI_COMM_SIMPLEX_TX))
    {
        return 1U;
    }
    return ((comm == SPI_COMM_HALF_DUPLEX) && ((cr1 & SPI_CR1_HDDIR) != 0U)) ? 1U : 0U;
}

static uint32_t Spi_RxOpen(uint32_t cfg2, uint32_t cr1)
{
    const uint32_t comm = Spi_Comm(cfg2);

    if ((comm == SPI_COMM_FULL_DUPLEX) || (comm == SPI_COMM_SIMPLEX_RX))
    {
        return 1U;
    }
    return ((comm == SPI_COMM_HALF_DUPLEX) && ((cr1 & SPI_CR1_HDDIR) == 0U)) ? 1U : 0U;
}

/* CR1 read-modify-write that never writes the trigger bits back (METHOD 1.4, KSM-34). */
static void Spi_Cr1Update(SPI_TypeDef *s, uint32_t clear, uint32_t set)
{
    s->CR1 = (s->CR1 & ~(SPI_CR1_TRIGGERS | clear)) | set;
}

SPL_Status SPI_Init(SPI_TypeDef *instance, const SPI_InitTypeDef *cfg)
{
    uint32_t max_bits;
    uint32_t fbytes;
    uint32_t frames_cap;
    uint32_t master;
    uint32_t crc_on;
    uint32_t full_poly;
    uint32_t ssiop;
    uint32_t cr1 = 0U;
    uint32_t cfg1;
    uint32_t cfg2;

    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg != (const SPI_InitTypeDef *)0, SPL_ERR_PARAM);
    max_bits = Spi_MaxBits(instance);
    fbytes = ((uint32_t)cfg->data_bits + 7U) / 8U;
    if (fbytes == 0U)
    {
        fbytes = 1U;
    }
    frames_cap = Spi_FifoBytes(instance) / fbytes;
    master = (cfg->mode == SPI_MODE_MASTER) ? 1U : 0U;
    crc_on = (cfg->crc_size != 0U) ? 1U : 0U;
    ssiop = ((cfg->options & SPI_OPT_NSS_ACTIVE_HIGH) != 0U) ? 1U : 0U;
    SPL_REQUIRE(cfg->mode <= SPI_MODE_MASTER, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->comm <= SPI_COMM_HALF_DUPLEX, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->data_bits >= SPI_BITS_MIN, SPL_ERR_PARAM);
    SPL_REQUIRE((uint32_t)cfg->data_bits <= max_bits, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->prescaler <= SPI_PRESC_DIV256, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->fifo_threshold >= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->fifo_threshold <= SPI_FTHLV_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(2U * (uint32_t)cfg->fifo_threshold <= frames_cap, SPL_ERR_PARAM);
    /* Code review O-4 (provisional, onay bekliyor): with 17..24 bit frames a single frame is seen
     * by neither RXWNE nor RXPLVL (RM0433 50.11.6) and RXP stays 0 while FTHLV > 0 (packet not
     * complete): SPI_Disable could not see the unread frame and SPE = 0 would drop it silently.
     * Packed (fifo_threshold > 1) 17..24 bit frames are refused; threshold 1 keeps RXP exact. */
    SPL_REQUIRE(!(((uint32_t)cfg->data_bits >= 17U) && ((uint32_t)cfg->data_bits <= 24U) &&
                  (cfg->fifo_threshold > 1U)),
                SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->nss <= SPI_NSS_HARD_OUT, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->midi <= 15U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->mssi <= 15U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->options & ~SPI_OPT_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->udr_detect <= SPI_UDR_DETECT_NSS, SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->udr_config <= SPI_UDR_CONFIG_LAST_TX, SPL_ERR_PARAM);
    /* Slave-only fields are not accepted for a master (they would be ignored silently). */
    SPL_REQUIRE(!((master != 0U) &&
                  ((cfg->udr_detect != 0U) || (cfg->udr_config != 0U) || (cfg->udr_pattern != 0U))),
                SPL_ERR_PARAM);
    /* Master-only fields are not accepted for a slave (RM0433 50.4.9 step 2a, 50.11.4 AFCNTR). */
    SPL_REQUIRE(!((master == 0U) && ((cfg->prescaler != 0U) || (cfg->midi != 0U) ||
                                     (cfg->mssi != 0U) || (cfg->nss == SPI_NSS_HARD_OUT) ||
                                     ((cfg->options & SPI_INIT_OPTIONS_MASTER_ONLY) != 0U))),
                SPL_ERR_PARAM);
    SPL_REQUIRE(!(((cfg->options & SPI_OPT_SSOM) != 0U) &&
                  ((cfg->nss != SPI_NSS_HARD_OUT) || (cfg->midi < 2U))),
                SPL_ERR_PARAM);
    /* MSSI acts only with the NSS output (RM0433 50.11.4: "when SSOE is enabled"). */
    SPL_REQUIRE(!((cfg->mssi != 0U) && (cfg->nss != SPI_NSS_HARD_OUT)), SPL_ERR_PARAM);
    /* RM0433 50.5.2 UDR "must avoid" list, configuration part: UDRDET = 00 with UDRCFG = 10
     * repeats undefined dummy data; UDRDET = 10 needs an NSS that toggles (not software NSS). */
    SPL_REQUIRE(!((master == 0U) && (cfg->udr_detect == SPI_UDR_DETECT_FRAME_BEGIN) &&
                  (cfg->udr_config == SPI_UDR_CONFIG_LAST_TX)),
                SPL_ERR_PARAM);
    SPL_REQUIRE(
        !((master == 0U) && (cfg->udr_detect == SPI_UDR_DETECT_NSS) && (cfg->nss == SPI_NSS_SOFT)),
        SPL_ERR_PARAM);
    SPL_REQUIRE(!(((cfg->options & SPI_OPT_HDDIR_TX) != 0U) && (cfg->comm != SPI_COMM_HALF_DUPLEX)),
                SPL_ERR_PARAM);
    SPL_REQUIRE((max_bits >= 32U) || (cfg->udr_pattern <= 0xFFFFU), SPL_ERR_PARAM);
    SPL_REQUIRE(((uint32_t)cfg->data_bits >= 32U) ||
                    (cfg->udr_pattern < ((uint32_t)1U << (cfg->data_bits & 31U))),
                SPL_ERR_PARAM);
    /* SPI-1a CRC rules. */
    SPL_REQUIRE(
        (crc_on != 0U) ||
            ((cfg->crc_poly == 0U) &&
             ((cfg->options & (SPI_OPT_CRC_FULL | SPI_OPT_TCRC_ONES | SPI_OPT_RCRC_ONES)) == 0U)),
        SPL_ERR_PARAM);
    SPL_REQUIRE((crc_on == 0U) || (cfg->crc_size >= SPI_BITS_MIN), SPL_ERR_PARAM);
    SPL_REQUIRE((crc_on == 0U) || ((uint32_t)cfg->crc_size <= max_bits), SPL_ERR_PARAM);
    SPL_REQUIRE((crc_on == 0U) || (((uint32_t)cfg->crc_size % (uint32_t)cfg->data_bits) == 0U),
                SPL_ERR_PARAM);
    /* ERRATA ES0392 2.22.3: CRC of a slave with UDRDET != 0 starts with a corrupted bit. */
    SPL_REQUIRE(!((crc_on != 0U) && (master == 0U) && (cfg->udr_detect != 0U)), SPL_ERR_PARAM);
    full_poly =
        (((uint32_t)cfg->data_bits == max_bits) || ((cfg->options & SPI_OPT_CRC_FULL) != 0U)) ? 1U
                                                                                              : 0U;
    /* CRCPOLY[31:16] is reserved and ignored on the 16 bit instances (RM0433 50.11.10), with
     * CRC33_17 set or not: a wider value would change the polynomial silently. */
    SPL_REQUIRE((crc_on == 0U) || (max_bits >= 32U) || (cfg->crc_poly <= 0xFFFFU), SPL_ERR_PARAM);
    SPL_REQUIRE((crc_on == 0U) || (full_poly != 0U) ||
                    (Spi_PolyLen(cfg->crc_poly) > (uint32_t)cfg->data_bits),
                SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & SPI_CR1_SPE) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((instance->CR1 & SPI_CR1_IOLOCK) == 0U, SPL_ERR_STATE); /* CFG2 write protected */
    /* RM0433 50.4.9 step 2f: I2SMOD must stay cleared (SPI1..3 only; no I2S on SPI4..6). */
    SPL_REQUIRE(
        !(IS_SPI_HIGHEND_INSTANCE(instance) && ((instance->I2SCFGR & SPI_I2SCFGR_I2SMOD) != 0U)),
        SPL_ERR_STATE);
    if ((instance->SR & SPI_SR_MODF) != 0U)
    {
        return SPL_ERR_HW; /* clear MODF (NSS inactive) first */
    }

    if (crc_on != 0U)
    {
        if (full_poly != 0U)
        {
            cr1 |= SPI_CR1_CRC33_17;
        }
        if ((cfg->options & SPI_OPT_TCRC_ONES) != 0U)
        {
            cr1 |= SPI_CR1_TCRCINI;
        }
        if ((cfg->options & SPI_OPT_RCRC_ONES) != 0U)
        {
            cr1 |= SPI_CR1_RCRCINI;
        }
    }
    if ((cfg->options & SPI_OPT_HDDIR_TX) != 0U)
    {
        cr1 |= SPI_CR1_HDDIR;
    }
    if ((cfg->options & SPI_OPT_MASRX) != 0U)
    {
        cr1 |= SPI_CR1_MASRX;
    }
    /* SSI only matters with software NSS: master inactive level, slave selected level. */
    if (cfg->nss == SPI_NSS_SOFT)
    {
        if (((master != 0U) && (ssiop == 0U)) || ((master == 0U) && (ssiop != 0U)))
        {
            cr1 |= SPI_CR1_SSI;
        }
    }

    cfg1 = ((uint32_t)cfg->prescaler << SPI_CFG1_MBR_Pos) |
           ((uint32_t)cfg->udr_detect << SPI_CFG1_UDRDET_Pos) |
           ((uint32_t)cfg->udr_config << SPI_CFG1_UDRCFG_Pos) |
           (((uint32_t)cfg->fifo_threshold - 1U) << SPI_CFG1_FTHLV_Pos) |
           (((uint32_t)cfg->data_bits - 1U) << SPI_CFG1_DSIZE_Pos);
    if (crc_on != 0U)
    {
        cfg1 |= SPI_CFG1_CRCEN | (((uint32_t)cfg->crc_size - 1U) << SPI_CFG1_CRCSIZE_Pos);
    }
    else
    {
        /* ERRATA ES0392 2.22.5: CRCEN = 0 needs CRCSIZE = 00111. */
        cfg1 |= (uint32_t)SPI_CRCSIZE_DEFAULT << SPI_CFG1_CRCSIZE_Pos;
    }

    cfg2 = ((uint32_t)cfg->comm << SPI_CFG2_COMM_Pos) | ((uint32_t)cfg->midi << SPI_CFG2_MIDI_Pos) |
           ((uint32_t)cfg->mssi << SPI_CFG2_MSSI_Pos); /* SP = 000 (Motorola) */
    if (master != 0U)
    {
        cfg2 |= SPI_CFG2_MASTER;
    }
    if (cfg->nss == SPI_NSS_SOFT)
    {
        cfg2 |= SPI_CFG2_SSM;
    }
    if (cfg->nss == SPI_NSS_HARD_OUT)
    {
        cfg2 |= SPI_CFG2_SSOE;
    }
    if (ssiop != 0U)
    {
        cfg2 |= SPI_CFG2_SSIOP;
    }
    if ((cfg->options & SPI_OPT_CPOL) != 0U)
    {
        cfg2 |= SPI_CFG2_CPOL;
    }
    if ((cfg->options & SPI_OPT_CPHA) != 0U)
    {
        cfg2 |= SPI_CFG2_CPHA;
    }
    if ((cfg->options & SPI_OPT_LSBFIRST) != 0U)
    {
        cfg2 |= SPI_CFG2_LSBFRST;
    }
    if ((cfg->options & SPI_OPT_IOSWP) != 0U)
    {
        cfg2 |= SPI_CFG2_IOSWP;
    }
    if ((cfg->options & SPI_OPT_SSOM) != 0U)
    {
        cfg2 |= SPI_CFG2_SSOM;
    }
    if ((cfg->options & SPI_OPT_AFCNTR) != 0U)
    {
        cfg2 |= SPI_CFG2_AFCNTR;
    }

    /* Order IER -> CR2 -> CRCPOLY -> UDRDR -> CR1 -> CFG1 -> CFG2 (CFG2 last: AFCNTR drives the
     * pins; CR1 before CFG2 so that SSI is right when SSM = 1 becomes effective). SPE = 0
     * throughout. */
    instance->IER = 0U;
    instance->CR2 = 0U;
    if (crc_on != 0U)
    {
        instance->CRCPOLY = cfg->crc_poly;
    }
    if (master == 0U)
    {
        instance->UDRDR = cfg->udr_pattern;
    }
    instance->CR1 = cr1;
    instance->CFG1 = cfg1;
    instance->CFG2 = cfg2;
    /* HW-042 (measured on H753 rev V): MODF is evaluated with SPE = 0 and stays set. Between the
     * CR1 and the CFG2 stores the new SSI meets the old SSIOP / MASTER / SSM (and in the other
     * order the old SSI meets the new CFG2: CR1 = 0 after reset + master, SSM, SSIOP = 0 raises
     * MODF), so a reconfiguration can leave a MODF that no NSS caused. With master and software NSS
     * the final SSI is the inactive level written above and no pin feeds the internal SS: any MODF
     * now is that transient. MODF was clear at entry (checked above), so no earlier fault is
     * hidden. */
    if ((master != 0U) && (cfg->nss == SPI_NSS_SOFT))
    {
        instance->IFCR = SPI_IFCR_MODFC;
    }
    return SPL_OK;
}

SPL_Status SPI_Enable(SPI_TypeDef *instance)
{
    uint32_t sr;
    uint32_t cfg1;
    uint32_t crc_bad;

    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    if ((instance->CR1 & SPI_CR1_SPE) != 0U)
    {
        return SPL_OK;
    }
    sr = instance->SR;
    if ((sr & SPI_SR_MODF) != 0U)
    {
        return SPL_ERR_HW; /* hardware refuses SPE = 1 while MODF = 1 (RM0433 50.11.1) */
    }
    cfg1 = instance->CFG1;
    /* ERRATA ES0392 2.22.5: CRCEN = 0, TSIZE > 0 and CRCSIZE < 00111 corrupt the last frame. */
    crc_bad = (((cfg1 & SPI_CFG1_CRCEN) == 0U) && ((instance->CR2 & SPI_CR2_TSIZE) != 0U) &&
               (((cfg1 & SPI_CFG1_CRCSIZE) >> SPI_CFG1_CRCSIZE_Pos) < SPI_CRCSIZE_DEFAULT))
                  ? 1U
                  : 0U;
    SPL_REQUIRE(crc_bad == 0U, SPL_ERR_STATE);
    /* RM0433 50.5.3: the CRC is sent / checked at the end of the block defined by CR2 only: an
     * endless transaction (TSIZE = 0) has none, so CRCEN = 1 with TSIZE = 0 would run unprotected.
     */
    SPL_REQUIRE(!(((cfg1 & SPI_CFG1_CRCEN) != 0U) && ((instance->CR2 & SPI_CR2_TSIZE) == 0U)),
                SPL_ERR_STATE);
    Spi_Cr1Update(instance, 0U, SPI_CR1_SPE);
    return SPL_OK;
}

SPL_Status SPI_Disable(SPI_TypeDef *instance)
{
    uint32_t cr1;
    uint32_t cfg2;
    uint32_t sr;
    uint32_t tsize;

    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    cr1 = instance->CR1;
    if ((cr1 & SPI_CR1_SPE) == 0U)
    {
        return SPL_OK;
    }
    cfg2 = instance->CFG2;
    sr = instance->SR;
    tsize = instance->CR2 & SPI_CR2_TSIZE;
    /* Master transfer in flight (RM0433 50.4.12; CSTART is cleared by EOT / suspension). */
    if (((cfg2 & SPI_CFG2_MASTER) != 0U) && ((cr1 & SPI_CR1_CSTART) != 0U))
    {
        uint32_t rx_endless;

        /* Code review O-1: SUSP together with CSTART = 1 is the MASRX automatic suspend (RxFIFO
         * full): the hardware does not advance until software reads the RxFIFO and clears SUSP,
         * so waiting never helps (METHOD 1.14: STATE, not BUSY). A hardware event: every level. */
        if ((sr & SPI_SR_SUSP) != 0U)
        {
            return SPL_ERR_STATE; /* read the RxFIFO, SPI_ClearFlags(SUSP), then Disable again */
        }
        if (tsize != 0U)
        {
            return SPL_BUSY;
        }
        rx_endless = ((Spi_RxOpen(cfg2, cr1) != 0U) && (Spi_TxOpen(cfg2, cr1) == 0U)) ? 1U : 0U;
        /* Code review O-2: CSTART clears itself at the end of the frame after CSUSP and CSUSP
         * reads as zero, so "never suspended" and "suspend requested, frame still running" cannot
         * be told apart: a hardware timing window, so a result at every level (FAST used to cut
         * the frame silently and return OK). STATE is kept (no guard is loosened): call
         * SPI_MasterSuspend, wait for SUSP = 1, then Disable. */
        if (rx_endless != 0U)
        {
            return SPL_ERR_STATE;
        }
        if ((Spi_TxOpen(cfg2, cr1) != 0U) && ((sr & SPI_SR_TXC) == 0U))
        {
            return SPL_BUSY;
        }
    }
    /* Result class (METHOD 1.11): SUSP can come from the MASRX automatic suspend and unread RX
     * data from the peer (slave) or from the end of a transfer: hardware events, kept at every
     * level (without them the unread data is flushed silently by SPE = 0). */
    if ((sr & SPI_SR_SUSP) != 0U)
    {
        return SPL_ERR_STATE; /* SPI_ClearFlags(SUSP) after the RxFIFO is read */
    }
    if ((sr & SPI_RX_PENDING) != 0U)
    {
        return SPL_ERR_STATE; /* read the RxFIFO empty first */
    }
    if ((sr & SPI_ALL_ERRORS) != 0U)
    {
        return SPL_ERR_HW; /* SPE = 0 would reset them: capture and clear first */
    }
    if (((cfg2 & SPI_CFG2_MASTER) == 0U) && (Spi_TxOpen(cfg2, cr1) != 0U) &&
        ((sr & SPI_SR_TXC) == 0U))
    {
        /* CCL-2 SPI-07: slave with TX open: TXC = 0 means TxFIFO data or a frame in flight (the
         * slave cannot know the master's frame length); SPE = 0 would cut it. SPI_Abort is the
         * deliberate cut. After the unread-data and error checks (same recovery order). */
        return SPL_BUSY;
    }
    /* ERRATA ES0392 2.22.4: no TXP / TXC interrupt may be enabled while SPE = 0. */
    instance->IER = instance->IER & ~SPI_IER_SPE0_BAD;
    Spi_Cr1Update(instance, SPI_CR1_SPE, 0U);
    return SPL_OK;
}

SPL_Status SPI_Abort(SPI_TypeDef *instance)
{
    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    instance->IER = instance->IER & ~SPI_IER_SPE0_BAD; /* ERRATA ES0392 2.22.4 */
    Spi_Cr1Update(instance, SPI_CR1_SPE, 0U);          /* deliberate: frame cut, flags reset */
    return SPL_OK;
}

SPL_Status SPI_SetTransferSize(SPI_TypeDef *instance, uint32_t tsize)
{
    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(tsize <= SPI_TSIZE_MAX, SPL_ERR_PARAM);
    SPL_REQUIRE(!((tsize == SPI_TSIZE_MAX) && ((instance->CFG1 & SPI_CFG1_CRCEN) != 0U)),
                SPL_ERR_PARAM); /* RM0433 50.11.2: 0xFFFF not allowed with the CRC */
    /* RM0433 50.5.3: no CRC in an endless transaction: TSIZE = 0 with CRCEN = 1 is refused. */
    SPL_REQUIRE(!((tsize == 0U) && ((instance->CFG1 & SPI_CFG1_CRCEN) != 0U)), SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CR1 & SPI_CR1_SPE) == 0U, SPL_ERR_STATE);
    /* ERRATA ES0392 2.22.4: TSIZE = 0 with EOTIE set and SPE = 0 raises a spurious TXC interrupt.
     */
    SPL_REQUIRE(!((tsize == 0U) && ((instance->IER & SPI_IER_EOTIE) != 0U)), SPL_ERR_STATE);
    instance->CR2 = tsize; /* TSER = 0 */
    return SPL_OK;
}

SPL_Status SPI_MasterStart(SPI_TypeDef *instance)
{
    uint32_t cr1;
    uint32_t sr;
    uint32_t nss_out_endless;

    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    sr = instance->SR;
    if ((sr & SPI_SR_MODF) != 0U)
    {
        return SPL_ERR_HW;
    }
    cr1 = instance->CR1;
    SPL_REQUIRE((cr1 & SPI_CR1_SPE) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((instance->CFG2 & SPI_CFG2_MASTER) != 0U, SPL_ERR_STATE);
    /* Code review O-3: SUSP is a hardware flag; with CSTART = 1 it is the MASRX automatic suspend
     * (RxFIFO full) and the transfer is NOT running. Checked before the "already started" return
     * (which used to answer OK) and kept at every level (result class). */
    if ((sr & SPI_SR_SUSP) != 0U)
    {
        return SPL_ERR_STATE; /* read the RxFIFO, SPI_ClearFlags(SUSP): the transfer then resumes */
    }
    if ((cr1 & SPI_CR1_CSTART) != 0U)
    {
        return SPL_OK; /* already started: no second trigger */
    }
    SPL_REQUIRE((sr & SPI_SR_EOT) == 0U, SPL_ERR_STATE); /* stale completion */
    nss_out_endless = (((instance->CFG2 & (SPI_CFG2_SSM | SPI_CFG2_SSOE)) == SPI_CFG2_SSOE) &&
                       ((instance->CR2 & SPI_CR2_TSIZE) == 0U))
                          ? 1U
                          : 0U;
    SPL_REQUIRE(nss_out_endless == 0U,
                SPL_ERR_STATE); /* RM0433 50.4.7: NSS output needs TSIZE > 0 */
    Spi_Cr1Update(instance, 0U, SPI_CR1_CSTART);
    return SPL_OK;
}

SPL_Status SPI_MasterSuspend(SPI_TypeDef *instance)
{
    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    if ((instance->SR & SPI_SR_MODF) != 0U)
    {
        return SPL_ERR_HW;
    }
    SPL_REQUIRE((instance->CR1 & SPI_CR1_SPE) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((instance->CFG2 & SPI_CFG2_MASTER) != 0U, SPL_ERR_STATE);
    Spi_Cr1Update(instance, 0U, SPI_CR1_CSUSP);
    return SPL_OK;
}

/* One frame into TXDR / out of RXDR; the access width follows the frame size (D-06). */
static void Spi_Push(SPI_TypeDef *s, uint32_t bits, uint32_t frame)
{
    if (bits <= 8U)
    {
        *(volatile uint8_t *)&s->TXDR = (uint8_t)frame;
    }
    else if (bits <= 16U)
    {
        SPI_REG16(s, TXDR) = (uint16_t)frame;
    }
    else
    {
        s->TXDR = frame;
    }
}

static uint32_t Spi_Pop(SPI_TypeDef *s, uint32_t bits)
{
    uint32_t v;

    if (bits <= 8U)
    {
        v = (uint32_t)*(volatile uint8_t *)&s->RXDR;
    }
    else if (bits <= 16U)
    {
        v = (uint32_t)SPI_REG16(s, RXDR);
    }
    else
    {
        v = s->RXDR;
    }
    return v;
}

SPL_Status SPI_TryWrite(SPI_TypeDef *instance, uint32_t frame)
{
    uint32_t cfg1;
    uint32_t bits;
    uint32_t sr;
    uint32_t cr1;
    uint32_t open;

    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    cfg1 = instance->CFG1;
    bits = Spi_Bits(cfg1);
    SPL_REQUIRE((bits >= 32U) || (frame < ((uint32_t)1U << (bits & 31U))), SPL_ERR_PARAM);
    sr = instance->SR;
    if ((sr & SPI_SR_MODF) != 0U)
    {
        return SPL_ERR_HW;
    }
    cr1 = instance->CR1;
    open = Spi_TxOpen(instance->CFG2, cr1);
    SPL_REQUIRE((cr1 & SPI_CR1_SPE) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(open != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((cfg1 & SPI_CFG1_FTHLV) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((sr & SPI_SR_TXTF) == 0U, SPL_ERR_STATE);
    if ((sr & SPI_SR_TXP) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    Spi_Push(instance, bits, frame);
    return SPL_OK;
}

SPL_Status SPI_TryRead(SPI_TypeDef *instance, uint32_t *frame)
{
    uint32_t cfg1;
    uint32_t sr;
    uint32_t cr1;
    uint32_t open;
    uint32_t v;

    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(frame != (uint32_t *)0, SPL_ERR_PARAM);
    sr = instance->SR;
    if ((sr & SPI_SR_MODF) != 0U)
    {
        return SPL_ERR_HW;
    }
    cfg1 = instance->CFG1;
    cr1 = instance->CR1;
    open = Spi_RxOpen(instance->CFG2, cr1);
    SPL_REQUIRE((cr1 & SPI_CR1_SPE) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(open != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((cfg1 & SPI_CFG1_FTHLV) == 0U, SPL_ERR_STATE);
    if ((sr & SPI_RX_ERRORS) != 0U)
    {
        return SPL_ERR_HW; /* RXDR not read, flags kept */
    }
    if ((sr & SPI_SR_RXP) == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    v = Spi_Pop(instance, Spi_Bits(cfg1)); /* pops one RXFIFO frame */
    *frame = v;
    return SPL_OK;
}

SPL_Status SPI_GetFlags(const SPI_TypeDef *instance, uint32_t *flags)
{
    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != (uint32_t *)0, SPL_ERR_PARAM);
    *flags = instance->SR & SPI_FLAGS_ALL;
    return SPL_OK;
}

SPL_Status SPI_ClearFlags(SPI_TypeDef *instance, uint32_t flags)
{
    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(flags != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((flags & ~SPI_CLEAR_ALL) == 0U, SPL_ERR_PARAM);
    instance->IFCR = flags; /* write-1-to-clear, never read-modify-write */
    (void)instance->SR;     /* read back (METHOD 1.7) */
    return SPL_OK;
}

SPL_Status SPI_GetFifoStatus(const SPI_TypeDef *instance, uint32_t *status)
{
    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(status != (uint32_t *)0, SPL_ERR_PARAM);
    *status = instance->SR & (SPI_SR_RXWNE | SPI_SR_RXPLVL);
    return SPL_OK;
}

SPL_Status SPI_GetCrc(const SPI_TypeDef *instance, uint32_t *tx_crc, uint32_t *rx_crc)
{
    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(tx_crc != (uint32_t *)0, SPL_ERR_PARAM);
    SPL_REQUIRE(rx_crc != (uint32_t *)0, SPL_ERR_PARAM);
    SPL_REQUIRE((instance->CFG1 & SPI_CFG1_CRCEN) != 0U, SPL_ERR_STATE);
    *tx_crc = instance->TXCRC;
    *rx_crc = instance->RXCRC;
    return SPL_OK;
}

SPL_Status SPI_ITConfig(SPI_TypeDef *instance, uint32_t it_mask, uint8_t enable)
{
    uint32_t spe_off;
    uint32_t bad_txp;
    uint32_t bad_eot;

    SPL_REQUIRE(Spi_Valid(instance) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(it_mask != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((it_mask & ~SPI_IT_ALL) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    spe_off = (((instance->CR1 & SPI_CR1_SPE) == 0U) && (enable != 0U)) ? 1U : 0U;
    /* ERRATA ES0392 2.22.4: TXP (and EOT / TXC with TSIZE = 0) are set while SPE = 0. */
    bad_txp = ((spe_off != 0U) && ((it_mask & SPI_IT_TXP) != 0U)) ? 1U : 0U;
    bad_eot = ((spe_off != 0U) && ((it_mask & SPI_IT_EOT) != 0U) &&
               ((instance->CR2 & SPI_CR2_TSIZE) == 0U))
                  ? 1U
                  : 0U;
    SPL_REQUIRE(bad_txp == 0U, SPL_ERR_STATE);
    SPL_REQUIRE(bad_eot == 0U, SPL_ERR_STATE);
    instance->IER = (instance->IER & ~it_mask) | ((enable != 0U) ? it_mask : 0U);
    return SPL_OK;
}

/* One CFG1 request bit; the other bits are kept (writable with SPE = 1, RM0433 50.11.3). */
static SPL_Status Spi_DmaBit(SPI_TypeDef *s, uint8_t enable, uint32_t bit, uint32_t closed_comm)
{
    uint32_t closed;

    SPL_REQUIRE(Spi_Valid(s) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(enable <= 1U, SPL_ERR_PARAM);
    closed = ((enable != 0U) && (Spi_Comm(s->CFG2) == closed_comm)) ? 1U : 0U;
    SPL_REQUIRE(closed == 0U, SPL_ERR_STATE); /* simplex: only the used direction (RM 50.4.14) */
    s->CFG1 = (s->CFG1 & ~bit) | ((enable != 0U) ? bit : 0U);
    return SPL_OK;
}

SPL_Status SPI_DmaTxConfig(SPI_TypeDef *instance, uint8_t enable)
{
    return Spi_DmaBit(instance, enable, SPI_CFG1_TXDMAEN, SPI_COMM_SIMPLEX_RX);
}

SPL_Status SPI_DmaRxConfig(SPI_TypeDef *instance, uint8_t enable)
{
    return Spi_DmaBit(instance, enable, SPI_CFG1_RXDMAEN, SPI_COMM_SIMPLEX_TX);
}

/* SCK divider of MBR codes 0..7 (RM0433 50.11.3). */
static const uint16_t spi_sck_div[8] = {2U, 4U, 8U, 16U, 32U, 64U, 128U, 256U};

SPL_Status SPI_CalcSckPeriodCycles(uint8_t prescaler, uint32_t kernel_hz, uint32_t cpu_hz,
                                   uint32_t *cycles)
{
    uint32_t divider;
    uint64_t num;
    uint64_t c;

    SPL_REQUIRE(prescaler <= SPI_PRESC_DIV256, SPL_ERR_PARAM);
    SPL_REQUIRE(kernel_hz != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cpu_hz != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(cycles != (uint32_t *)0, SPL_ERR_PARAM);
    divider = spi_sck_div[prescaler & 7U];
    num = (uint64_t)divider * (uint64_t)cpu_hz;
    c = (num + (uint64_t)kernel_hz - 1U) / (uint64_t)kernel_hz;
    SPL_REQUIRE(c <= 0xFFFFFFFFULL, SPL_ERR_PARAM);
    *cycles = (uint32_t)c;
    return SPL_OK;
}
