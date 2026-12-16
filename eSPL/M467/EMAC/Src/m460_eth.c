/* Autometry ETH driver for the Nuvoton M460 EMAC0 (Synopsys DWC MAC 10/100 3.7). Inc/m460_eth.h,
 * Docs/ETH_CONTRACT_M460.md. Port of the Autometry STM32F4 ETH driver: same API, same E-nn rows, same order of register
 * writes; the M460 differences are the M-nn rows (register map, MDC table, Debug register offset, Bus Mode fields, MAC
 * interrupt mask, clock / reset checks, no RMII select). No static state, every check a plain if, waits bounded by the
 * caller's poll_budget. */
#include <stddef.h>
#include "m460_eth.h"

#define ETH_MAGIC 0x45544D34UL /* "ETM4" */

/* MAC Configuration (Register 0) */
#define ETHP_MACCR_RE 0x00000004UL
#define ETHP_MACCR_TE 0x00000008UL
#define ETHP_MACCR_ACS 0x00000080UL   /* automatic pad / CRC strip; kept 0 (*len = FL - 4 relies on it) */
#define ETHP_MACCR_IPC 0x00000400UL   /* checksum offload (type 2 engine) */
#define ETHP_MACCR_DM 0x00000800UL
#define ETHP_MACCR_LM 0x00001000UL
#define ETHP_MACCR_FES 0x00004000UL
#define ETHP_MACCR_RSVD15 0x00008000UL /* bit 15, reset value 1; kept 1 (M-01) */
#define ETHP_MACCR_JD 0x00400000UL
#define ETHP_MACCR_WD 0x00800000UL
#define ETHP_MACCR_CST 0x02000000UL   /* CRC strip for type frames; kept 0 */
/* MAC Frame Filter (Register 1) */
#define ETHP_MACFFR_PR 0x00000001UL
#define ETHP_MACFFR_PM 0x00000010UL
#define ETHP_MACFFR_DBF 0x00000020UL
/* GMII Address (Register 4, M-04): PA 15:11, GR 10:6, CR 5:2, GW 1, GB 0 */
#define ETHP_MII_GB 0x00000001UL
#define ETHP_MII_GW 0x00000002UL
#define ETHP_MDIO_PA_POS 11U
#define ETHP_MDIO_MR_POS 6U
#define ETHP_MDIO_CR_POS 2U
#define ETHP_MIIDR_MASK 0x0000FFFFUL
/* Debug (Register 9, offset 0x24, M-06; bit layout as the F4 MACDBGR): TXFSTS 24, TWCSTS 22, TRCSTS 21:20, TFCSTS 18:17,
 * TPESTS 16, RXFSTS 9:8. TXPAUSED (19) is not part of the Tx busy mask (as F4). */
#define ETHP_DBG_TXFSTS 0x01000000UL
#define ETHP_DBG_TWCSTS 0x00400000UL
#define ETHP_DBG_TRCSTS 0x00300000UL
#define ETHP_DBG_TFCSTS 0x00060000UL
#define ETHP_DBG_TPESTS 0x00010000UL
#define ETHP_DBG_TXBUSY (ETHP_DBG_TXFSTS | ETHP_DBG_TWCSTS | ETHP_DBG_TRCSTS | ETHP_DBG_TFCSTS | ETHP_DBG_TPESTS)
#define ETHP_DBG_RXFSTS 0x00000300UL
/* MAC Interrupt Mask (Register 15, M-07): the only MAC sources are TSIS (9) and PMTIS (3); both masked */
#define ETHP_MACIMR_VALUE 0x00000208UL
/* Bus Mode (Register 1000, M-09): AAL 25, USP 23, RPBL 22:17, FB 16, PBL 13:8, ATDS 7, DSL 6:2, SWR 0; bits 15:14
 * reserved (no Rx:Tx priority ratio field) */
#define ETHP_DMABMR_SWR 0x00000001UL
#define ETHP_DMABMR_DSL 0x0000007CUL
#define ETHP_DMABMR_ATDS 0x00000080UL
#define ETHP_DMABMR_PBL16 0x00001000UL
#define ETHP_DMABMR_FB 0x00010000UL
#define ETHP_DMABMR_RPBL16 0x00200000UL
#define ETHP_DMABMR_USP 0x00800000UL
#define ETHP_DMABMR_AAL 0x02000000UL
/* address-aligned fixed bursts of 16 beats (AHB INCR16 maximum) both ways, enhanced descriptors, DSL = 0 */
#define ETHP_DMABMR_VALUE                                                                                                   \
    (ETHP_DMABMR_AAL | ETHP_DMABMR_USP | ETHP_DMABMR_RPBL16 | ETHP_DMABMR_FB | ETHP_DMABMR_PBL16 | ETHP_DMABMR_ATDS)
/* Status (Register 1005): TS 22:20, RS 19:17 */
#define ETHP_DMASR_TPS_STOPPED 0x00000000UL
#define ETHP_DMASR_TUS 0x00000020UL
#define ETHP_DMASR_TBUS 0x00000004UL
/* Operation Mode (Register 1006) */
#define ETHP_DMAOMR_SR 0x00000002UL
#define ETHP_DMAOMR_OSF 0x00000004UL
#define ETHP_DMAOMR_ST 0x00002000UL
#define ETHP_DMAOMR_FTF 0x00100000UL
#define ETHP_DMAOMR_TSF 0x00200000UL
#define ETHP_DMAOMR_RSF 0x02000000UL
#define ETHP_DMAOMR_DT 0x04000000UL /* frames with only checksum engine errors are delivered, not dropped */
/* Interrupt Enable (Register 1007) */
#define ETHP_DMAIER_AIE 0x00008000UL
#define ETHP_DMAIER_NIE 0x00010000UL

/* Normal Tx descriptor TDES0 control bits (same as F4) */
#define TDES0_OWN 0x80000000UL
#define TDES0_IC 0x40000000UL
#define TDES0_LS 0x20000000UL
#define TDES0_FS 0x10000000UL
#define TDES0_TER 0x00200000UL
#define TDES0_CIC_FULL 0x00C00000UL /* bits 23:22 = 11: IPv4 header + TCP / UDP / ICMP checksum with pseudo-header */
#define ETHP_TDES1_TBS2_POS 16U     /* TDES1 28:16 TBS2 (ring mode buffer 2 size) */
#define ETHP_TDES1_TBS_MASK 0x1FFFU /* TBS1 12:0, TBS2 28:16: 13 bits each */
/* Rx descriptor */
#define RDES0_OWN 0x80000000UL
#define RDES1_RER 0x00008000UL
#define RDES1_RBS1_MASK 0x00001FFFUL
#define RDES0_ESA 0x00000001UL
#define RDES0_RE 0x00000008UL
#define RDES0_RWT 0x00000010UL
#define RDES0_LCO 0x00000040UL
#define RDES0_OE 0x00000800UL
#define RDES0_FRAME_ERR (ETH_RDES0_CE | RDES0_RE | RDES0_RWT | RDES0_LCO | RDES0_OE | ETH_RDES0_DE)
#define RDES4_IPPT_MASK 0x00000007UL
#define RDES4_IPPT_UDP 0x00000001UL
#define RDES4_IPPT_TCP 0x00000002UL
#define RDES4_IPPT_ICMP 0x00000003UL
#define RDES4_IPHE 0x00000008UL
#define RDES4_IPPE 0x00000010UL
#define RDES4_IPCB 0x00000020UL
#define RDES4_IPV4PR 0x00000040UL
#define RDES4_IPV6PR 0x00000080UL
#define ETHP_TYPE_IPV4_HI 0x08U
#define ETHP_TYPE_IPV4_LO 0x00U

#define ETHP_DMAOMR_BASE (ETHP_DMAOMR_TSF | ETHP_DMAOMR_RSF | ETHP_DMAOMR_OSF)
#define ETHP_MACCR_BASE (ETHP_MACCR_RSVD15)
#define ETHP_MACCR_LINK (ETHP_MACCR_FES | ETHP_MACCR_DM)
#define ETHP_MACCR_MUST_BE_ZERO                                                                                             \
    (ETHP_MACCR_IPC | ETHP_MACCR_ACS | ETHP_MACCR_CST | ETHP_MACCR_LM | ETHP_MACCR_WD | ETHP_MACCR_JD | ETHP_MACCR_TE |     \
     ETHP_MACCR_RE | ETHP_MACCR_LINK)
typedef char Eth_MaccrBaseCheck[((ETHP_MACCR_BASE & ETHP_MACCR_MUST_BE_ZERO) == 0U) ? 1 : -1];
typedef char Eth_DmabmrCheck[((ETHP_DMABMR_VALUE & (ETHP_DMABMR_DSL | ETHP_DMABMR_SWR)) == 0U) ? 1 : -1];
typedef char Eth_DescSizeCheck[(sizeof(ETH_Desc) == 32U) ? 1 : -1];
/* ERR_CL_M46X_171: limits against the descriptor fields (RDES1.RBS1, TDES1.TBS1 / TBS2: 13 bits) and one frame per buffer */
typedef char Eth_RxBufMaxCheck[(ETH_RXBUF_MAX <= RDES1_RBS1_MASK) ? 1 : -1];
typedef char Eth_RxBufMinCheck[(ETH_RXBUF_MIN >= ETH_RX_FL_MAX) ? 1 : -1];
typedef char Eth_FrameMaxCheck[(ETH_FRAME_MAX <= ETHP_TDES1_TBS_MASK) ? 1 : -1];
/* register map offsets (TRM EMAC register map) */
typedef char Eth_OffDbgCheck[(offsetof(ETH_GMAC_T, MACDBGR) == 0x24U) ? 1 : -1];
typedef char Eth_OffImrCheck[(offsetof(ETH_GMAC_T, MACIMR) == 0x3CU) ? 1 : -1];
typedef char Eth_OffA0Check[(offsetof(ETH_GMAC_T, MACA0LR) == 0x44U) ? 1 : -1];
typedef char Eth_OffDmaCheck[(offsetof(ETH_GMAC_T, DMABMR) == 0x1000U) ? 1 : -1];
typedef char Eth_OffOmrCheck[(offsetof(ETH_GMAC_T, DMAOMR) == 0x1018U) ? 1 : -1];
typedef char Eth_OffHwfCheck[(offsetof(ETH_GMAC_T, DMAHWFR) == 0x1058U) ? 1 : -1];

#define ETHP_NIS_SOURCES (ETH_DMA_TI | ETH_DMA_TBU | ETH_DMA_RI | ETH_DMA_ERI)
#define ETHP_AIS_SOURCES                                                                                                    \
    (ETH_DMA_TPS | ETH_DMA_TJT | ETH_DMA_RO | ETH_DMA_TU | ETH_DMA_RBU | ETH_DMA_RPS | ETH_DMA_RWT | ETH_DMA_ETI |         \
     ETH_DMA_FBE)
#define ETHP_DMASR_W1C (ETH_DMA_IRQ_MASK | ETH_DMA_AIS | ETH_DMA_NIS)

#define ETHP_HZ_PER_2US 500000UL /* cycles in 2 us = hclk / 500000 */

static uint32_t Eth_Addr(const void *p)
{
    return (uint32_t)(uintptr_t)p;
}

/* ERR_CL_M46X_167: 1 when [p, p + len) lies in the SRAM the EMAC DMA uses (ETH_SRAM_START .. ETH_SRAM_END) */
static uint32_t Eth_InSram(const void *p, uint32_t len)
{
    /* uintptr_t, not Eth_Addr (uint32_t): on a 64-bit host build a cut address whose low 32 bits fall in the window was
     * accepted; on the Cortex-M4 both are the same 32-bit compare */
    uintptr_t a = (uintptr_t)p;

    return ((a >= (uintptr_t)ETH_SRAM_START) && (a < (uintptr_t)ETH_SRAM_END) &&
            ((uintptr_t)len <= ((uintptr_t)ETH_SRAM_END - a)))
               ? 1U
               : 0U;
}

static uint32_t Eth_NextIndex(uint32_t i, uint32_t count)
{
    uint32_t n = i + 1U;

    return (n >= count) ? 0U : n;
}

/* M-05: a second write to the same CSR within a few RMII clock cycles may be lost in the Synopsys core's clock domain
 * crossing (documented for the same core by ST, ES0182 2.16.6; Nuvoton publishes no M460 errata). Worst case 10 Mbit/s
 * RMII (2.5 MHz): 4 cycles = 1.6 us. loops = HCLK cycles in 2 us; each iteration takes at least one cycle. */
static uint32_t Eth_CdcLoops(uint32_t hclk_hz)
{
    return (hclk_hz / ETHP_HZ_PER_2US) + 1U;
}

static void Eth_CdcDelay(uint32_t loops)
{
    uint32_t i;

    for (i = 0U; i < loops; i++)
    {
        __NOP();
    }
}

/* MDC divider (GMII Address CR 5:2, M-04): MDC <= 2.5 MHz. Codes: 0010 20-35 MHz /16, 0011 35-60 /26, 0000 60-100 /42,
 * 0001 100-150 /62, 0100 150-250 /102 (0101 250-300 /124 not needed: ETH_HCLK_MAX 200 MHz) */
static uint32_t Eth_MdcCode(uint32_t hclk)
{
    uint32_t cr;

    if (hclk < 35000000UL)
    {
        cr = 2U;
    }
    else if (hclk < 60000000UL)
    {
        cr = 3U;
    }
    else if (hclk < 100000000UL)
    {
        cr = 0U;
    }
    else if (hclk < 150000000UL)
    {
        cr = 1U;
    }
    else
    {
        cr = 4U;
    }
    return cr << ETHP_MDIO_CR_POS;
}

static uint32_t Eth_FilterBits(uint32_t flags)
{
    uint32_t ffr = 0U;

    if ((flags & ETH_FLAG_PROMISC) != 0U)
    {
        ffr |= ETHP_MACFFR_PR;
    }
    if ((flags & ETH_FLAG_ALL_MULTICAST) != 0U)
    {
        ffr |= ETHP_MACFFR_PM;
    }
    if ((flags & ETH_FLAG_NO_BROADCAST) != 0U)
    {
        ffr |= ETHP_MACFFR_DBF;
    }
    return ffr;
}

/* M-02 / ERR_CL_M46X_178: EMAC0 clock on and reset released; registers are neither readable nor writable otherwise (the
 * calls without a handle check this themselves) */
static uint32_t Eth_Clocked(void)
{
    return (((CLK->AHBCLK0 & CLK_AHBCLK0_EMAC0CKEN_Msk) != 0U) && ((SYS->IPRST0 & SYS_IPRST0_EMAC0RST_Msk) == 0U)) ? 1U
                                                                                                             : 0U;
}

static uint32_t Eth_SrDone(void)
{
    return ((ETH_GMAC->DMABMR & ETHP_DMABMR_SWR) == 0U) ? 1U : 0U;
}

static uint32_t Eth_MdioIdle(void)
{
    return ((ETH_GMAC->MACMIIAR & ETHP_MII_GB) == 0U) ? 1U : 0U;
}

/* E04 step 2: Tx process stopped (000) only; suspended (110) may still have a frame on the wire (F4 F-20, same core) */
static uint32_t Eth_TxDmaIdle(void)
{
    return ((ETH_GMAC->DMASR & ETH_DMASR_TPS_MASK) == ETHP_DMASR_TPS_STOPPED) ? 1U : 0U;
}

/* E04 step 3 / 7: the whole Tx path idle in the Debug register (F4 F-13) */
static uint32_t Eth_TxFifoEmpty(void)
{
    return ((ETH_GMAC->MACDBGR & ETHP_DBG_TXBUSY) == 0U) ? 1U : 0U;
}

static uint32_t Eth_RxFifoEmpty(void)
{
    return ((ETH_GMAC->MACDBGR & ETHP_DBG_RXFSTS) == 0U) ? 1U : 0U;
}

static uint32_t Eth_FlushDone(void)
{
    return ((ETH_GMAC->DMAOMR & ETHP_DMAOMR_FTF) == 0U) ? 1U : 0U;
}

/* E04 step 8: both DMA processes stopped: the list address registers may be written only then */
static uint32_t Eth_DmaStopped(void)
{
    return ((ETH_GMAC->DMASR & (ETH_DMASR_TPS_MASK | ETH_DMASR_RPS_MASK)) == 0U) ? 1U : 0U;
}

static SPL_Status Eth_Wait(uint32_t (*done)(void), uint32_t budget)
{
    uint32_t left = budget;

    while (done() == 0U)
    {
        if (left == 0U)
        {
            return SPL_ERR_TIMEOUT;
        }
        left--;
    }
    return SPL_OK;
}

/* 1 when RDES0.ES comes from the checksum engine alone: offload on, no frame error bit, extended status valid with IPPE or
 * IPHE (F4 F-18, same core; board check on the M460 in P5) */
static uint32_t Eth_CsumOnlyError(const ETH_Handle *h, uint32_t d0, uint32_t d4)
{
    return ((h->rx_ipc != 0U) && ((d0 & (RDES0_FRAME_ERR | RDES0_ESA)) == RDES0_ESA) &&
            ((d4 & (RDES4_IPPE | RDES4_IPHE)) != 0U)) ? 1U : 0U;
}

static uint8_t *Eth_RxBuf(const ETH_Handle *h, uint32_t i)
{
    return (h->rx_bufs != NULL) ? h->rx_bufs[i] : &h->rx_buf[i * h->rx_buf_size];
}

/* Rings and indices to the start state; Rx OWN written last per descriptor behind a __DMB, __DSB before the list
 * address registers */
static void Eth_ResetRings(ETH_Handle *h)
{
    uint32_t i;

    h->tx_head = 0U;
    h->tx_tail = 0U;
    h->tx_used = 0U;
    h->rx_next = 0U;
    h->rx_held = 0U;
    h->rx_swapped = 0U;
    for (i = 0U; i < h->tx_count; i++)
    {
        h->tx_ring[i].d1 = 0U;
        h->tx_ring[i].d2 = 0U;
        h->tx_ring[i].d3 = 0U;
        h->tx_ring[i].d4 = 0U;
        h->tx_ring[i].d5 = 0U;
        h->tx_ring[i].d6 = 0U;
        h->tx_ring[i].d7 = 0U;
        h->tx_ring[i].d0 = (i == (h->tx_count - 1U)) ? TDES0_TER : 0U;
    }
    for (i = 0U; i < h->rx_count; i++)
    {
        h->rx_ring[i].d1 = (h->rx_buf_size & RDES1_RBS1_MASK) | ((i == (h->rx_count - 1U)) ? RDES1_RER : 0U);
        h->rx_ring[i].d2 = Eth_Addr(Eth_RxBuf(h, i));
        h->rx_ring[i].d3 = 0U;
        h->rx_ring[i].d4 = 0U;
        h->rx_ring[i].d5 = 0U;
        h->rx_ring[i].d6 = 0U;
        h->rx_ring[i].d7 = 0U;
        __DMB();
        h->rx_ring[i].d0 = RDES0_OWN;
    }
    __DSB();
    ETH_GMAC->DMARDLAR = Eth_Addr(h->rx_ring);
    ETH_GMAC->DMATDLAR = Eth_Addr(h->tx_ring);
}

SPL_Status ETH_Init(ETH_Handle *h, const ETH_Config *cfg)
{
    uint32_t i;

    if ((h == NULL) || (cfg == NULL))
    {
        return SPL_ERR_PARAM;
    }
    if ((cfg->mac[0] & 1U) != 0U)
    {
        return SPL_ERR_PARAM; /* multicast / broadcast address */
    }
    if (((uint32_t)cfg->mac[0] | (uint32_t)cfg->mac[1] | (uint32_t)cfg->mac[2] | (uint32_t)cfg->mac[3] |
         (uint32_t)cfg->mac[4] | (uint32_t)cfg->mac[5]) == 0U)
    {
        return SPL_ERR_PARAM;
    }
    if ((cfg->hclk_hz < ETH_HCLK_MIN) || (cfg->hclk_hz > ETH_HCLK_MAX))
    {
        return SPL_ERR_PARAM;
    }
    if (cfg->poll_budget == 0U)
    {
        return SPL_ERR_PARAM;
    }
    if ((cfg->tx_ring == NULL) || (cfg->rx_ring == NULL) || ((cfg->rx_buf == NULL) && (cfg->rx_bufs == NULL)))
    {
        return SPL_ERR_PARAM;
    }
    if ((cfg->tx_count < ETH_RING_MIN) || (cfg->tx_count > ETH_RING_MAX) || (cfg->rx_count < ETH_RING_MIN) ||
        (cfg->rx_count > ETH_RING_MAX))
    {
        return SPL_ERR_PARAM;
    }
    if ((cfg->rx_buf_size < ETH_RXBUF_MIN) || (cfg->rx_buf_size > ETH_RXBUF_MAX) || ((cfg->rx_buf_size & 3U) != 0U))
    {
        return SPL_ERR_PARAM;
    }
    /* ERR_CL_M46X_177: rx_buf is ignored (may be any value) when rx_bufs is set: aligned only when used */
    if (((Eth_Addr(cfg->tx_ring) | Eth_Addr(cfg->rx_ring) | ((cfg->rx_bufs == NULL) ? Eth_Addr(cfg->rx_buf) : 0U)) & 3U) !=
        0U)
    {
        return SPL_ERR_PARAM;
    }
    /* ERR_CL_M46X_167: rings and buffers inside SRAM */
    if ((Eth_InSram(cfg->tx_ring, cfg->tx_count * (uint32_t)sizeof(ETH_Desc)) == 0U) ||
        (Eth_InSram(cfg->rx_ring, cfg->rx_count * (uint32_t)sizeof(ETH_Desc)) == 0U) ||
        ((cfg->rx_bufs == NULL) && (Eth_InSram(cfg->rx_buf, cfg->rx_count * cfg->rx_buf_size) == 0U)))
    {
        return SPL_ERR_PARAM;
    }
    if (cfg->rx_bufs != NULL)
    {
        for (i = 0U; i < cfg->rx_count; i++)
        {
            if ((cfg->rx_bufs[i] == NULL) || ((Eth_Addr(cfg->rx_bufs[i]) & 3U) != 0U) ||
                (Eth_InSram(cfg->rx_bufs[i], cfg->rx_buf_size) == 0U))
            {
                return SPL_ERR_PARAM;
            }
        }
    }
    if ((cfg->flags & ~ETH_FLAG_MASK) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    if ((cfg->offload & ~ETH_OFFLOAD_MASK) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    /* M-02: EMAC0 clock on and not held in reset (registers not writable otherwise) */
    if (Eth_Clocked() == 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((ETH_GMAC->MACCR & (ETHP_MACCR_TE | ETHP_MACCR_RE)) != 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((ETH_GMAC->DMAOMR & (ETHP_DMAOMR_ST | ETHP_DMAOMR_SR)) != 0U)
    {
        return SPL_ERR_STATE;
    }

    h->magic = 0U;
    h->running = 0U;
    /* software reset, one full write; it needs REF_CLK (bounded wait) */
    ETH_GMAC->DMABMR = ETHP_DMABMR_SWR;
    if (Eth_Wait(Eth_SrDone, cfg->poll_budget) != SPL_OK)
    {
        return SPL_ERR_TIMEOUT;
    }

    h->rings_stale = 0U;
    h->poll_budget = cfg->poll_budget;
    h->cdc_loops = Eth_CdcLoops(cfg->hclk_hz);
    h->mdc_cr = Eth_MdcCode(cfg->hclk_hz);
    h->tx_ring = cfg->tx_ring;
    h->tx_count = cfg->tx_count;
    h->rx_ring = cfg->rx_ring;
    h->rx_count = cfg->rx_count;
    h->rx_buf = cfg->rx_buf;
    h->rx_buf_size = cfg->rx_buf_size;
    h->rx_bufs = cfg->rx_bufs;
    h->rx_ipc = ((cfg->offload & ETH_OFFLOAD_RX_CSUM) != 0U) ? 1U : 0U;
    h->tx_cic = ((cfg->offload & ETH_OFFLOAD_TX_CSUM) != 0U) ? TDES0_CIC_FULL : 0U;
    h->maccr_base = ETHP_MACCR_BASE | ((h->rx_ipc != 0U) ? ETHP_MACCR_IPC : 0U);
    h->dmaomr_base = ETHP_DMAOMR_BASE | ((h->rx_ipc != 0U) ? ETHP_DMAOMR_DT : 0U);

    /* M-05: Bus Mode is written a second time after the SWR write */
    Eth_CdcDelay(h->cdc_loops);
    ETH_GMAC->DMABMR = ETHP_DMABMR_VALUE;
    ETH_GMAC->DMAIER = 0U;
    Eth_ResetRings(h);
    /* M-07: the MAC time stamp and PMT interrupts never reach the EMAC0 IRQ (both features unused) */
    ETH_GMAC->MACIMR = ETHP_MACIMR_VALUE;
    /* MAC address 0: high word first, the low word write completes the update */
    ETH_GMAC->MACA0HR = ((uint32_t)cfg->mac[5] << 8U) | (uint32_t)cfg->mac[4];
    ETH_GMAC->MACA0LR = ((uint32_t)cfg->mac[3] << 24U) | ((uint32_t)cfg->mac[2] << 16U) | ((uint32_t)cfg->mac[1] << 8U) |
                        (uint32_t)cfg->mac[0];
    ETH_GMAC->MACFFR = Eth_FilterBits(cfg->flags);
    /* reset speed (10 Mbit/s half duplex) until ETH_SetLink */
    ETH_GMAC->MACCR = h->maccr_base;
    /* Operation Mode last (DMA initialisation order); ST / SR stay 0 */
    ETH_GMAC->DMAOMR = h->dmaomr_base;
    h->magic = ETH_MAGIC;
    return SPL_OK;
}

SPL_Status ETH_Start(ETH_Handle *h)
{
    uint32_t link;

    if (h == NULL)
    {
        return SPL_ERR_PARAM;
    }
    if ((h->magic != ETH_MAGIC) || (h->running != 0U) || (h->rings_stale != 0U))
    {
        return SPL_ERR_STATE;
    }
    /* F4 F-19 (same core): a Status UNF left by ETH_Stop keeps the Tx DMA suspended; W1C of UNF and TU only */
    ETH_GMAC->DMASR = ETHP_DMASR_TUS | ETHP_DMASR_TBUS;
    /* M-11 (ERR_CL_M46X_165): TRM EMAC "Initialization" order: transmitter on, then both DMA processes started, then the
     * receiver on last, so no frame enters the Rx FIFO before the Rx DMA runs (the F4 port enabled TE and RE first) */
    link = ETH_GMAC->MACCR & ETHP_MACCR_LINK;
    Eth_CdcDelay(h->cdc_loops);
    ETH_GMAC->MACCR = link | h->maccr_base | ETHP_MACCR_TE;
    Eth_CdcDelay(h->cdc_loops);
    ETH_GMAC->DMAOMR = h->dmaomr_base | ETHP_DMAOMR_ST | ETHP_DMAOMR_SR;
    ETH_GMAC->DMARPDR = 0U; /* any value; the Rx DMA re-reads its current descriptor */
    /* M-05: second MAC Configuration write of this call */
    Eth_CdcDelay(h->cdc_loops);
    ETH_GMAC->MACCR = link | h->maccr_base | ETHP_MACCR_TE | ETHP_MACCR_RE;
    h->running = 1U;
    return SPL_OK;
}

SPL_Status ETH_Stop(ETH_Handle *h)
{
    SPL_Status st;

    if (h == NULL)
    {
        return SPL_ERR_PARAM;
    }
    if ((h->magic != ETH_MAGIC) || (h->running == 0U))
    {
        return SPL_ERR_STATE;
    }
    Eth_CdcDelay(h->cdc_loops);
    /* (1) stop the Tx DMA; one full write, SR still 1 */
    ETH_GMAC->DMAOMR = h->dmaomr_base | ETHP_DMAOMR_SR;
    /* (2) Tx DMA stopped (not suspended) */
    st = Eth_Wait(Eth_TxDmaIdle, h->poll_budget);
    /* (3) Tx path idle */
    if (st == SPL_OK)
    {
        st = Eth_Wait(Eth_TxFifoEmpty, h->poll_budget);
    }
    /* (4) MAC transmitter and receiver off, one write; written also after a timeout */
    ETH_GMAC->MACCR = (ETH_GMAC->MACCR & ETHP_MACCR_LINK) | h->maccr_base;
    /* (5) Rx FIFO drained to memory */
    if (st == SPL_OK)
    {
        st = Eth_Wait(Eth_RxFifoEmpty, h->poll_budget);
    }
    /* (6) stop the Rx DMA; second Operation Mode write of this call (M-05) */
    Eth_CdcDelay(h->cdc_loops);
    ETH_GMAC->DMAOMR = h->dmaomr_base;
    /* (7) flush only with the Tx path idle, read right before the flush; Operation Mode is not written again until FTF has
     * cleared */
    if (st == SPL_OK)
    {
        if (Eth_TxFifoEmpty() == 0U)
        {
            st = SPL_ERR_TIMEOUT;
        }
        else
        {
            Eth_CdcDelay(h->cdc_loops);
            ETH_GMAC->DMAOMR = h->dmaomr_base | ETHP_DMAOMR_FTF;
            st = Eth_Wait(Eth_FlushDone, h->poll_budget);
        }
    }
    /* (8) the rings are rewritten only with both DMA processes stopped */
    if (st == SPL_OK)
    {
        st = Eth_Wait(Eth_DmaStopped, h->poll_budget);
    }
    h->running = 0U;
    if (st != SPL_OK)
    {
        h->rings_stale = 1U;
        return st;
    }
    /* ERR_CL_M46X_168: the stop set TPS / RPS (AIS) and may leave RI / TI of dropped frames: every status flag is cleared
     * with both processes stopped, so no stale event reaches the IRQ or the next ETH_Start. Interrupt Enable is kept. */
    ETH_GMAC->DMASR = ETHP_DMASR_W1C;
    Eth_ResetRings(h);
    return SPL_OK;
}

SPL_Status ETH_Abort(ETH_Handle *h)
{
    if (h == NULL)
    {
        return SPL_ERR_PARAM;
    }
    if (h->magic != ETH_MAGIC)
    {
        return SPL_ERR_STATE;
    }
    Eth_CdcDelay(h->cdc_loops);
    if ((ETH_GMAC->DMAOMR & ETHP_DMAOMR_FTF) == 0U)
    {
        ETH_GMAC->DMAOMR = h->dmaomr_base;
    }
    ETH_GMAC->MACCR = (ETH_GMAC->MACCR & ETHP_MACCR_LINK) | h->maccr_base;
    /* ERR_CL_M46X_168: the handle becomes invalid: no EMAC0 interrupt until ETH_Init (which also writes DMAIER = 0); the
     * processes may still be stopping, flags they set later stay latched with every enable off */
    ETH_GMAC->DMAIER = 0U;
    ETH_GMAC->DMASR = ETHP_DMASR_W1C;
    h->running = 0U;
    h->magic = 0U;
    return SPL_OK;
}

SPL_Status ETH_SetLink(const ETH_Handle *h, uint32_t speed_mbps, uint32_t full_duplex)
{
    uint32_t cr;

    if (h == NULL)
    {
        return SPL_ERR_PARAM;
    }
    if (((speed_mbps != 10U) && (speed_mbps != 100U)) || (full_duplex > 1U))
    {
        return SPL_ERR_PARAM;
    }
    if ((h->magic != ETH_MAGIC) || (h->running != 0U))
    {
        return SPL_ERR_STATE;
    }
    if ((ETH_GMAC->MACCR & (ETHP_MACCR_TE | ETHP_MACCR_RE)) != 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((ETH_GMAC->DMAOMR & (ETHP_DMAOMR_ST | ETHP_DMAOMR_SR)) != 0U)
    {
        return SPL_ERR_STATE;
    }
    cr = h->maccr_base;
    if (speed_mbps == 100U)
    {
        cr |= ETHP_MACCR_FES;
    }
    if (full_duplex != 0U)
    {
        cr |= ETHP_MACCR_DM;
    }
    Eth_CdcDelay(h->cdc_loops);
    ETH_GMAC->MACCR = cr;
    return SPL_OK;
}

SPL_Status ETH_MdioRead(const ETH_Handle *h, uint32_t phy, uint32_t reg, uint16_t *val)
{
    if ((h == NULL) || (val == NULL))
    {
        return SPL_ERR_PARAM;
    }
    if ((phy > 31U) || (reg > 31U))
    {
        return SPL_ERR_PARAM;
    }
    if (h->magic != ETH_MAGIC)
    {
        return SPL_ERR_STATE;
    }
    if ((ETH_GMAC->MACMIIAR & ETHP_MII_GB) != 0U)
    {
        return SPL_BUSY;
    }
    ETH_GMAC->MACMIIAR = (phy << ETHP_MDIO_PA_POS) | (reg << ETHP_MDIO_MR_POS) | h->mdc_cr | ETHP_MII_GB;
    if (Eth_Wait(Eth_MdioIdle, h->poll_budget) != SPL_OK)
    {
        return SPL_ERR_TIMEOUT;
    }
    *val = (uint16_t)(ETH_GMAC->MACMIIDR & ETHP_MIIDR_MASK);
    return SPL_OK;
}

SPL_Status ETH_MdioWrite(const ETH_Handle *h, uint32_t phy, uint32_t reg, uint16_t val)
{
    if (h == NULL)
    {
        return SPL_ERR_PARAM;
    }
    if ((phy > 31U) || (reg > 31U))
    {
        return SPL_ERR_PARAM;
    }
    if (h->magic != ETH_MAGIC)
    {
        return SPL_ERR_STATE;
    }
    if ((ETH_GMAC->MACMIIAR & ETHP_MII_GB) != 0U)
    {
        return SPL_BUSY;
    }
    /* data first: GMII Data must be valid when GB is set */
    ETH_GMAC->MACMIIDR = (uint32_t)val;
    ETH_GMAC->MACMIIAR =
        (phy << ETHP_MDIO_PA_POS) | (reg << ETHP_MDIO_MR_POS) | h->mdc_cr | ETHP_MII_GW | ETHP_MII_GB;
    return Eth_Wait(Eth_MdioIdle, h->poll_budget);
}

static SPL_Status Eth_Submit(ETH_Handle *h, const uint8_t *buf, uint32_t len, const uint8_t *buf2, uint32_t len2)
{
    ETH_Desc *d;
    uint32_t d0;

    if ((h->magic != ETH_MAGIC) || (h->running == 0U))
    {
        return SPL_ERR_STATE;
    }
    if (h->tx_used >= h->tx_count)
    {
        return SPL_WOULD_BLOCK;
    }
    d = &h->tx_ring[h->tx_head];
    if ((d->d0 & TDES0_OWN) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    d->d2 = Eth_Addr(buf);
    d->d3 = Eth_Addr(buf2);
    d->d1 = len | (len2 << ETHP_TDES1_TBS2_POS);
    __DMB();
    d0 = TDES0_OWN | TDES0_IC | TDES0_LS | TDES0_FS | h->tx_cic;
    if (h->tx_head == (h->tx_count - 1U))
    {
        d0 |= TDES0_TER; /* the write-back clears every control bit: TER is written again on every use */
    }
    d->d0 = d0;
    __DSB();
    ETH_GMAC->DMATPDR = 0U; /* a poll demand on every submit, whatever TU shows */
    h->tx_head = Eth_NextIndex(h->tx_head, h->tx_count);
    h->tx_used++;
    return SPL_OK;
}

SPL_Status ETH_TxSubmit(ETH_Handle *h, const uint8_t *buf, uint32_t len)
{
    if ((h == NULL) || (buf == NULL))
    {
        return SPL_ERR_PARAM;
    }
    if ((len < ETH_FRAME_MIN) || (len > ETH_FRAME_MAX))
    {
        return SPL_ERR_PARAM;
    }
    if (Eth_InSram(buf, len) == 0U)
    {
        return SPL_ERR_PARAM; /* ERR_CL_M46X_167: the EMAC DMA reads the frame from SRAM only */
    }
    return Eth_Submit(h, buf, len, (const uint8_t *)0, 0U);
}

SPL_Status ETH_TxSubmit2(ETH_Handle *h, const uint8_t *buf, uint32_t len, const uint8_t *buf2, uint32_t len2)
{
    if ((h == NULL) || (buf == NULL) || (buf2 == NULL))
    {
        return SPL_ERR_PARAM;
    }
    if ((len == 0U) || (len2 == 0U) || (len > ETH_FRAME_MAX) || (len2 > ETH_FRAME_MAX) || ((len + len2) < ETH_FRAME_MIN) ||
        ((len + len2) > ETH_FRAME_MAX))
    {
        return SPL_ERR_PARAM;
    }
    if ((Eth_InSram(buf, len) == 0U) || (Eth_InSram(buf2, len2) == 0U))
    {
        return SPL_ERR_PARAM; /* ERR_CL_M46X_167 */
    }
    return Eth_Submit(h, buf, len, buf2, len2);
}

SPL_Status ETH_TxReclaim(ETH_Handle *h, const uint8_t **buf, uint32_t *status)
{
    uint32_t d0;

    if ((h == NULL) || (buf == NULL) || (status == NULL))
    {
        return SPL_ERR_PARAM;
    }
    if (h->magic != ETH_MAGIC)
    {
        return SPL_ERR_STATE;
    }
    if (h->tx_used == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    d0 = h->tx_ring[h->tx_tail].d0;
    if ((d0 & TDES0_OWN) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    __DMB();
    *buf = (const uint8_t *)(uintptr_t)h->tx_ring[h->tx_tail].d2;
    *status = d0;
    h->tx_tail = Eth_NextIndex(h->tx_tail, h->tx_count);
    h->tx_used--;
    return ((d0 & ETH_TDES0_ES) != 0U) ? SPL_ERR_HW : SPL_OK;
}

uint32_t ETH_RxReady(const ETH_Handle *h)
{
    if ((h == NULL) || (h->magic != ETH_MAGIC) || (h->running == 0U) || (h->rx_held != 0U))
    {
        return 0U;
    }
    return ((h->rx_ring[h->rx_next].d0 & RDES0_OWN) == 0U) ? 1U : 0U;
}

uint32_t ETH_TxDone(const ETH_Handle *h)
{
    if ((h == NULL) || (h->magic != ETH_MAGIC) || (h->tx_used == 0U))
    {
        return 0U;
    }
    return ((h->tx_ring[h->tx_tail].d0 & TDES0_OWN) == 0U) ? 1U : 0U;
}

SPL_Status ETH_RxPoll(ETH_Handle *h, uint8_t **buf, uint32_t *len, uint32_t *status)
{
    uint32_t d0;
    uint32_t fl;
    uint32_t es;

    if ((h == NULL) || (buf == NULL) || (len == NULL) || (status == NULL))
    {
        return SPL_ERR_PARAM;
    }
    if ((h->magic != ETH_MAGIC) || (h->running == 0U) || (h->rx_held != 0U))
    {
        return SPL_ERR_STATE;
    }
    d0 = h->rx_ring[h->rx_next].d0;
    if ((d0 & RDES0_OWN) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    __DMB();
    fl = (d0 & ETH_RDES0_FL_MASK) >> ETH_RDES0_FL_POS;
    es = d0 & ETH_RDES0_ES;
    if ((es != 0U) && (Eth_CsumOnlyError(h, d0, h->rx_ring[h->rx_next].d4) != 0U))
    {
        es = 0U;
    }
    h->rx_cur = Eth_RxBuf(h, h->rx_next);
    *buf = h->rx_cur;
    *status = d0;
    h->rx_held = 1U;
    h->rx_swapped = 0U;
    /* FL is valid only with LS = 1 and DE = 0; with ATDS = 1 RDES0 bit 7 is not the giant flag: FL is range checked */
    if ((es != 0U) || ((d0 & ETH_RDES0_DE) != 0U) || ((d0 & (ETH_RDES0_FS | ETH_RDES0_LS)) != (ETH_RDES0_FS | ETH_RDES0_LS)) ||
        (fl < ETH_RX_FL_MIN) || (fl > ETH_RX_FL_MAX))
    {
        *len = 0U;
        return SPL_ERR_HW;
    }
    *len = fl - 4U;
    return SPL_OK;
}

SPL_Status ETH_RxRelease(ETH_Handle *h)
{
    ETH_Desc *d;
    uint32_t i;

    if (h == NULL)
    {
        return SPL_ERR_PARAM;
    }
    if ((h->magic != ETH_MAGIC) || (h->running == 0U) || (h->rx_held == 0U))
    {
        return SPL_ERR_STATE;
    }
    i = h->rx_next;
    d = &h->rx_ring[i];
    d->d1 = (h->rx_buf_size & RDES1_RBS1_MASK) | ((i == (h->rx_count - 1U)) ? RDES1_RER : 0U);
    d->d2 = Eth_Addr(Eth_RxBuf(h, i));
    __DMB();
    d->d0 = RDES0_OWN;
    __DSB();
    ETH_GMAC->DMARPDR = 0U; /* a suspended Rx DMA (ring was full) resumes */
    h->rx_next = Eth_NextIndex(i, h->rx_count);
    h->rx_held = 0U;
    return SPL_OK;
}

SPL_Status ETH_RxSwap(ETH_Handle *h, uint8_t *buf)
{
    if ((h == NULL) || (buf == NULL) || ((Eth_Addr(buf) & 3U) != 0U))
    {
        return SPL_ERR_PARAM;
    }
    if (Eth_InSram(buf, h->rx_buf_size) == 0U)
    {
        return SPL_ERR_PARAM; /* ERR_CL_M46X_167; rx_buf_size is 0 in a zeroed handle: start address only */
    }
    if ((h->magic != ETH_MAGIC) || (h->running == 0U) || (h->rx_bufs == NULL) || (h->rx_held == 0U) ||
        (h->rx_swapped != 0U))
    {
        return SPL_ERR_STATE;
    }
    h->rx_bufs[h->rx_next] = buf;
    h->rx_swapped = 1U;
    return SPL_OK;
}

SPL_Status ETH_RxGetCsum(const ETH_Handle *h, uint32_t *result)
{
    uint32_t d0;
    uint32_t d4;
    uint32_t pt;
    const uint8_t *f;
    uint32_t r = ETH_RXCSUM_NONE;

    if ((h == NULL) || (result == NULL))
    {
        return SPL_ERR_PARAM;
    }
    if ((h->magic != ETH_MAGIC) || (h->rx_held == 0U))
    {
        return SPL_ERR_STATE;
    }
    d0 = h->rx_ring[h->rx_next].d0;
    d4 = h->rx_ring[h->rx_next].d4;
    pt = d4 & RDES4_IPPT_MASK;
    f = h->rx_cur;
    if ((h->rx_ipc != 0U) && ((d0 & RDES0_FRAME_ERR) == 0U) &&
        ((d0 & (ETH_RDES0_FS | ETH_RDES0_LS | RDES0_ESA)) == (ETH_RDES0_FS | ETH_RDES0_LS | RDES0_ESA)))
    {
        if (((d4 & RDES4_IPPE) != 0U) || (((d4 & RDES4_IPHE) != 0U) && ((d4 & (RDES4_IPV4PR | RDES4_IPV6PR)) != 0U)))
        {
            r = ETH_RXCSUM_BAD;
        }
        else if (((d4 & (RDES4_IPV4PR | RDES4_IPV6PR | RDES4_IPCB | RDES4_IPHE)) == RDES4_IPV4PR) &&
                 ((pt == RDES4_IPPT_UDP) || (pt == RDES4_IPPT_TCP) || (pt == RDES4_IPPT_ICMP)) &&
                 (f[12] == ETHP_TYPE_IPV4_HI) && (f[13] == ETHP_TYPE_IPV4_LO))
        {
            r = ETH_RXCSUM_OK;
        }
        else
        {
            /* not checked by the engine: the software checks */
        }
    }
    *result = r;
    return SPL_OK;
}

SPL_Status ETH_GetDmaStatus(uint32_t *flags)
{
    if (flags == NULL)
    {
        return SPL_ERR_PARAM;
    }
    if (Eth_Clocked() == 0U)
    {
        return SPL_ERR_STATE; /* ERR_CL_M46X_178: *flags not written */
    }
    *flags = ETH_GMAC->DMASR;
    return SPL_OK;
}

SPL_Status ETH_ClearDmaStatus(uint32_t mask)
{
    if ((mask & ~ETHP_DMASR_W1C) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    if (Eth_Clocked() == 0U)
    {
        return SPL_ERR_STATE; /* ERR_CL_M46X_178 */
    }
    ETH_GMAC->DMASR = mask; /* W1C: the mask itself is written */
    return SPL_OK;
}

static uint32_t Eth_IerValue(uint32_t sources)
{
    uint32_t ier = sources;

    if ((sources & ETHP_NIS_SOURCES) != 0U)
    {
        ier |= ETHP_DMAIER_NIE;
    }
    if ((sources & ETHP_AIS_SOURCES) != 0U)
    {
        ier |= ETHP_DMAIER_AIE;
    }
    return ier;
}

SPL_Status ETH_IrqEnable(uint32_t mask)
{
    if ((mask & ~ETH_DMA_IRQ_MASK) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    if (Eth_Clocked() == 0U)
    {
        return SPL_ERR_STATE; /* ERR_CL_M46X_178 */
    }
    ETH_GMAC->DMAIER = Eth_IerValue((ETH_GMAC->DMAIER & ETH_DMA_IRQ_MASK) | mask);
    return SPL_OK;
}

SPL_Status ETH_IrqDisable(uint32_t mask)
{
    uint32_t ier;
    uint32_t clr;

    if ((mask & ~ETH_DMA_IRQ_MASK) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    if (Eth_Clocked() == 0U)
    {
        return SPL_ERR_STATE; /* ERR_CL_M46X_178 */
    }
    ier = Eth_IerValue((ETH_GMAC->DMAIER & ETH_DMA_IRQ_MASK) & ~mask);
    /* ERR_CL_M46X_170: the disabled sources' latched flags are cleared, and NIS / AIS when no source of the group is enabled
     * any more, so a later interrupt of another source does not show them */
    clr = mask;
    if ((ier & ETHP_DMAIER_NIE) == 0U)
    {
        clr |= ETH_DMA_NIS;
    }
    if ((ier & ETHP_DMAIER_AIE) == 0U)
    {
        clr |= ETH_DMA_AIS;
    }
    ETH_GMAC->DMAIER = ier;
    ETH_GMAC->DMASR = clr;
    return SPL_OK;
}

SPL_Status ETH_SetRxFilter(uint32_t flags)
{
    if ((flags & ~ETH_FLAG_MASK) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    if (Eth_Clocked() == 0U)
    {
        return SPL_ERR_STATE; /* ERR_CL_M46X_178 */
    }
    Eth_CdcDelay(Eth_CdcLoops(ETH_HCLK_MAX));
    ETH_GMAC->MACFFR = Eth_FilterBits(flags);
    return SPL_OK;
}
