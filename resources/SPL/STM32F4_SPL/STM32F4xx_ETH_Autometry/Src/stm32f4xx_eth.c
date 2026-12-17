/* Autometry ETH driver for STM32F405/407/415/417 (Inc/stm32f4xx_eth.h, Docs/ETH_CONTRACT.md). RMII, one ring pair, enhanced
 * descriptors (EDFE = 1, F-18) in ring mode. No static state: rings and indices live in the caller's ETH_Handle (D-3, ERR_CL_F4ETH_062 /
 * 070). Every check is a plain if (D-2). Waits are bounded by the caller's poll_budget (D-7, ERR_CL_F4ETH_017).
 * Comments name the contract rule (F-nn hardware fact, E-nn API row, D-n decision) and the ST driver defect it avoids
 * (ERR_CL_F4ETH_nnn in resources/Doc/HATA_ANALIZI_F4_ETH.md). */
#include <stddef.h>
#include "stm32f4xx_eth.h"

#define ETH_MAGIC 0x45544834UL /* "ETH4" */

#define ETH_CLKS (RCC_AHB1ENR_ETHMACEN | RCC_AHB1ENR_ETHMACTXEN | RCC_AHB1ENR_ETHMACRXEN)

/* ETH_MACDBGR, RM0090 33.8.1, offset 0x34 (F-11). The CMSIS ETH_TypeDef has no field there (RESERVED1[1], ERR_CL_F4_126 note):
 * the register is addressed from the ETH base. Bits: TFNE 24 (Tx FIFO not empty), TFWA 22 (Tx FIFO write active), TFRS
 * 21:20 (Tx FIFO read controller: 00 idle, 01 read, 10 waiting for the MAC TxStatus, 11 writing status / flushing), MTFCS
 * 18:17 (MAC transmit frame controller: 00 idle), MMTEA 16 (MII transmit engine active), RFFL 9:8 (Rx FIFO fill level).
 * MTP (19, transmitter in pause) is not part of the Tx idle mask: a pause from the link partner may last, nothing is in
 * flight then. */
#define ETHP_MACDBGR_OFFSET 0x34U
#define ETHP_MACDBGR_TFNE 0x01000000UL
#define ETHP_MACDBGR_TFWA 0x00400000UL
#define ETHP_MACDBGR_TFRS 0x00300000UL
#define ETHP_MACDBGR_MTFCS 0x00060000UL
#define ETHP_MACDBGR_MMTEA 0x00010000UL
#define ETHP_MACDBGR_TXBUSY (ETHP_MACDBGR_TFNE | ETHP_MACDBGR_TFWA | ETHP_MACDBGR_TFRS | ETHP_MACDBGR_MTFCS | ETHP_MACDBGR_MMTEA)
#define ETHP_MACDBGR_RFFL 0x00000300UL

/* MACCR bits without a CMSIS name (RM0090 33.8.1 ETH_MACCR, reset value 0x0000 8000) */
#define ETHP_MACCR_CSTF 0x02000000UL   /* bit 25: CRC strip for type frames; kept 0 (F-09: *len = FL - 4 relies on it) */
#define ETHP_MACCR_RSVD15 0x00008000UL /* bit 15: reserved, "must be kept at reset value" (1) */

/* Normal Tx descriptor TDES0 control bits (RM0090 33.6.7, F-04). Own constants: ST's ETH_DMATxDesc_FirstSegment /
 * LastSegment are wrong bits (ERR_CL_F4ETH_052). */
#define TDES0_OWN 0x80000000UL
#define TDES0_IC 0x40000000UL
#define TDES0_LS 0x20000000UL
#define TDES0_FS 0x10000000UL
#define TDES0_TER 0x00200000UL
#define TDES0_CIC_FULL 0x00C00000UL
#define ETHP_TDES1_TBS2_POS 16U /* TDES1 28:16 TBS2 (ring mode buffer 2 size) */ /* bits 23:22 = 11: IPv4 header + TCP / UDP / ICMP checksum with pseudo-header */
/* Normal Rx descriptor (RM0090 33.6.8, F-05) */
#define RDES0_OWN 0x80000000UL
#define RDES1_RER 0x00008000UL
#define RDES1_RBS1_MASK 0x00001FFFUL
/* Enhanced Rx descriptor (RM0090 33.6.8, EDFE = 1, F-18): RDES0.ESA (bit 0) = RDES4 valid; RDES4 extended status */
#define RDES0_ESA 0x00000001UL
/* RDES0 frame errors other than the checksum engine's (RM 33.6.8): CE 1, RE 3, RWT 4, LCO 6, OE 11, DE 14 */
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
/* DMAOMR bit 26 DTCEFD (RM0090 33.8.2): frames with only checksum engine errors are delivered, not dropped */
#define ETHP_DMAOMR_DTCEFD 0x04000000UL

/* DMABMR (RM 33.8.2): address-aligned fixed bursts, separate Rx / Tx burst length 32 beats, round robin Rx:Tx = 2:1,
 * enhanced descriptors (EDFE = 1, 32 bytes, F-18), DSL = 0 (contiguous ring), DA = 0. */
#define ETHP_DMABMR_VALUE                                                                                                   \
    (ETH_DMABMR_AAB | ETH_DMABMR_USP | ETH_DMABMR_RDP_32Beat | ETH_DMABMR_FB | ETH_DMABMR_RTPR_2_1 | ETH_DMABMR_PBL_32Beat | \
     ETH_DMABMR_EDE)
/* DMAOMR without ST / SR / FTF: store and forward both ways (D-8; ERRATA ES0182 2.16.4 / 2.16.5 / 2.16.10, F-14),
 * operate on second frame, error and undersized frames dropped (FEF = FUGF = 0), RTC / TTC unused. */
#define ETHP_DMAOMR_BASE (ETH_DMAOMR_TSF | ETH_DMAOMR_RSF | ETH_DMAOMR_OSF)
/* MACCR without TE / RE / FES / DM: IPCO only with ETH_OFFLOAD_RX_CSUM (h->maccr_base), no pad / CRC strip (APCS = 0, CSTF = 0;
 * ERR_CL_F4ETH_063), watchdog and jabber on, 96 bit IFG, retry on, carrier sense on, no loopback. */
#define ETHP_MACCR_BASE (ETHP_MACCR_RSVD15)
#define ETHP_MACCR_LINK (ETH_MACCR_FES | ETH_MACCR_DM)
#define ETHP_MACCR_MUST_BE_ZERO                                                                                             \
    (ETH_MACCR_IPCO | ETH_MACCR_APCS | ETHP_MACCR_CSTF | ETH_MACCR_LM | ETH_MACCR_WD | ETH_MACCR_JD | ETH_MACCR_TE |      \
     ETH_MACCR_RE | ETHP_MACCR_LINK)
/* compile-time check of the two base values above */
typedef char Eth_MaccrBaseCheck[((ETHP_MACCR_BASE & ETHP_MACCR_MUST_BE_ZERO) == 0U) ? 1 : -1];
typedef char Eth_DmabmrCheck[((ETHP_DMABMR_VALUE & (ETH_DMABMR_DSL | ETH_DMABMR_SR)) == 0U) ? 1 : -1];
typedef char Eth_DescSizeCheck[(sizeof(ETH_Desc) == 32U) ? 1 : -1]; /* EDFE = 1 with DSL = 0: 8 words per descriptor */

/* DMAIER summary enables and their sources (RM 33.8.2 ETH_DMAIER NISE / AISE lists) */
#define ETHP_NIS_SOURCES (ETH_DMA_TI | ETH_DMA_TBU | ETH_DMA_RI | ETH_DMA_ERI)
#define ETHP_AIS_SOURCES                                                                                                    \
    (ETH_DMA_TPS | ETH_DMA_TJT | ETH_DMA_RO | ETH_DMA_TU | ETH_DMA_RBU | ETH_DMA_RPS | ETH_DMA_RWT | ETH_DMA_ETI |         \
     ETH_DMA_FBE)
#define ETHP_DMASR_W1C (ETH_DMA_IRQ_MASK | ETH_DMA_AIS | ETH_DMA_NIS)

#define ETHP_MDIO_PA_POS 11U
#define ETHP_MDIO_MR_POS 6U
#define ETHP_MDIO_CR_POS 2U
#define ETHP_HZ_PER_2US 500000UL /* cycles in 2 us = hclk / 500000 */

static uint32_t Eth_Addr(const void *p)
{
    return (uint32_t)(uintptr_t)p;
}

static volatile uint32_t *Eth_MacDbgr(void)
{
    return (volatile uint32_t *)((uintptr_t)ETH + ETHP_MACDBGR_OFFSET);
}

static uint32_t Eth_NextIndex(uint32_t i, uint32_t count)
{
    uint32_t n = i + 1U;

    return (n >= count) ? 0U : n;
}

/* ERRATA ES0182 2.16.6 (F-12, D-10): a second write to the same MAC / DMA register within 4 TX_CLK / RX_CLK cycles may be
 * lost. Worst case is 10 Mbit/s RMII (2.5 MHz): 4 cycles = 1.6 us. loops = HCLK cycles in 2 us; every iteration takes at
 * least one cycle (the NOP), so the delay is >= 2 us at any flash wait state. This is a fixed delay, not a wait for a
 * flag. It replaces ST's "read, delay, write back" (ERR_CL_F4ETH_001 / 010 / 011 / 016: the write back re-armed trigger
 * bits and advanced the wake-up pointer) and ST's SysTick based _eth_delay_ (ERR_CL_F4ETH_018). */
static uint32_t Eth_F12Loops(uint32_t hclk_hz)
{
    return (hclk_hz / ETHP_HZ_PER_2US) + 1U;
}

static void Eth_F12Delay(uint32_t loops)
{
    uint32_t i;

    for (i = 0U; i < loops; i++)
    {
        __NOP();
    }
}

/* MDC divider (MACMIIAR.CR, RM 33.8.1, F-08): MDC <= 2.5 MHz; codes 101..111 are reserved and never used */
static uint32_t Eth_MdcCode(uint32_t hclk)
{
    uint32_t cr;

    if (hclk < 35000000UL)
    {
        cr = 2U; /* 20-35 MHz, /16 */
    }
    else if (hclk < 60000000UL)
    {
        cr = 3U; /* 35-60 MHz, /26 */
    }
    else if (hclk < 100000000UL)
    {
        cr = 0U; /* 60-100 MHz, /42 */
    }
    else if (hclk < 150000000UL)
    {
        cr = 1U; /* 100-150 MHz, /62 */
    }
    else
    {
        cr = 4U; /* 150-180 MHz, /102 */
    }
    return cr << ETHP_MDIO_CR_POS;
}

static uint32_t Eth_FilterBits(uint32_t flags)
{
    uint32_t ffr = 0U;

    if ((flags & ETH_FLAG_PROMISC) != 0U)
    {
        ffr |= ETH_MACFFR_PM;
    }
    if ((flags & ETH_FLAG_ALL_MULTICAST) != 0U)
    {
        ffr |= ETH_MACFFR_PAM;
    }
    if ((flags & ETH_FLAG_NO_BROADCAST) != 0U)
    {
        ffr |= ETH_MACFFR_BFD;
    }
    return ffr;
}

/* Wait predicates: each reads its register through ETH on every call (no cached pointer). */
static uint32_t Eth_SrDone(void)
{
    return ((ETH->DMABMR & ETH_DMABMR_SR) == 0U) ? 1U : 0U;
}

static uint32_t Eth_MdioIdle(void)
{
    return ((ETH->MACMIIAR & ETH_MACMIIAR_MB) == 0U) ? 1U : 0U;
}

/* E04 step 2: TPS stopped (000) only, RM 33.8.2 DMASR. F-20 (board 2026-12-01): with OSF the Tx DMA moves the last frame
 * into the FIFO, reads the next (CPU owned) descriptor and shows suspended (110) while that frame is still on the wire and
 * its TDES0 is still OWN = 1. Suspended was accepted here before: the step (7) flush then cut the frame (TDES0 UF + FF,
 * DMASR.TUS, F-19). After ST = 0 the DMA writes the status of that frame and goes to stopped; a suspended DMA with
 * nothing pending goes to stopped at once (board: within the first read). Longest wait: one frame on the wire (about
 * 125 us at 100 Mbit/s, 1.25 ms at 10 Mbit/s). */
static uint32_t Eth_TxDmaIdle(void)
{
    return ((ETH->DMASR & ETH_DMASR_TPS) == ETH_DMASR_TPS_Stopped) ? 1U : 0U;
}

/* F-13 (revised 2026-12-01): the whole Tx path idle, not only the FIFO empty. TFNE = 0 comes when the MAC has read the last
 * word; the TxFIFO read controller then still waits for the MAC TxStatus (TFRS = 10) while the frame tail goes out, and a
 * flush that meets that status leaves the read controller stuck (ES0182 2.16.3, "one clock cycle after receiving the
 * status"; RM MACDBGR TFRS). Stricter form of the erratum workaround; the board Tx stall after Stop / Start was F-19.
 * F-20: on the F407 board (rev 2) MACDBGR read 0 in every sample, also while a frame was on the wire; this wait is kept
 * (RM0090 documents the register) but the frame on the wire is waited for by step (2), not here. */
static uint32_t Eth_TxFifoEmpty(void)
{
    return ((*Eth_MacDbgr() & ETHP_MACDBGR_TXBUSY) == 0U) ? 1U : 0U;
}

static uint32_t Eth_RxFifoEmpty(void)
{
    return ((*Eth_MacDbgr() & ETHP_MACDBGR_RFFL) == 0U) ? 1U : 0U;
}

static uint32_t Eth_FlushDone(void)
{
    return ((ETH->DMAOMR & ETH_DMAOMR_FTF) == 0U) ? 1U : 0U;
}

/* E04 step 8: both DMA processes stopped (000): the list address registers may be written only then (RM DMARDLAR /
 * DMATDLAR) */
static uint32_t Eth_DmaStopped(void)
{
    return ((ETH->DMASR & (ETH_DMASR_TPS | ETH_DMASR_RPS)) == 0U) ? 1U : 0U;
}

/* Bounded wait (D-7): budget iterations at most, then SPL_ERR_TIMEOUT */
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

/* Rings and indices to the start state (Init after the software reset, E04 step 8 with both DMA processes stopped).
 * Tx: all descriptors CPU owned, TER on the last (ring mode). Rx: per descriptor RDES1 (RBS1, RER on the last), RDES2
 * (buffer), RDES3 = 0, __DMB, then RDES0 = OWN: the DMA never sees OWN before the buffer fields (E02, ERR_CL_F4ETH_055 /
 * 069). The __DSB completes every descriptor write before the list address registers are written. */
/* F-18 (board, HW-F4E-11): the MAC sets RDES0.ES for a frame whose only error is the checksum engine's (DTCEFD = 1 delivers
 * it). 1 when ES comes from that alone: offload on, no frame error bit, extended status valid with IPPE or IPHE. */
static uint32_t Eth_CsumOnlyError(const ETH_Handle *h, uint32_t d0, uint32_t d4)
{
    return ((h->rx_ipc != 0U) && ((d0 & (RDES0_FRAME_ERR | RDES0_ESA)) == RDES0_ESA) &&
            ((d4 & (RDES4_IPPE | RDES4_IPHE)) != 0U)) ? 1U : 0U;
}

/* buffer of Rx descriptor i: the caller's table (D-12) or the contiguous array */
static uint8_t *Eth_RxBuf(const ETH_Handle *h, uint32_t i)
{
    return (h->rx_bufs != NULL) ? h->rx_bufs[i] : &h->rx_buf[i * h->rx_buf_size];
}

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
    ETH->DMARDLAR = Eth_Addr(h->rx_ring);
    ETH->DMATDLAR = Eth_Addr(h->tx_ring);
}

SPL_Status ETH_SelectRmii(void)
{
    if ((RCC->APB2ENR & RCC_APB2ENR_SYSCFGEN) == 0U)
    {
        return SPL_ERR_STATE;
    }
    /* F-01 (RM 9.3.2): MII_RMII_SEL "must be done while the MAC is under reset and before enabling the MAC clocks" */
    if ((RCC->AHB1RSTR & RCC_AHB1RSTR_ETHMACRST) == 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((RCC->AHB1ENR & ETH_CLKS) != 0U)
    {
        return SPL_ERR_STATE;
    }
    /* RATIONALE: SYSCFG_PMC holds other fields (ADCxDC2 on some parts): read-modify-write of bit 23 only */
    SYSCFG->PMC = SYSCFG->PMC | SYSCFG_PMC_MII_RMII_SEL;
    return SPL_OK;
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
        return SPL_ERR_PARAM; /* F-08: no valid MDC divider */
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
    /* RDES1.RBS1 must be a multiple of 4 (RM 33.6.8); >= 1524 keeps a whole frame in one buffer (D-1, ERR_CL_F4ETH_073) */
    if ((cfg->rx_buf_size < ETH_RXBUF_MIN) || (cfg->rx_buf_size > ETH_RXBUF_MAX) || ((cfg->rx_buf_size & 3U) != 0U))
    {
        return SPL_ERR_PARAM;
    }
    if (((Eth_Addr(cfg->tx_ring) | Eth_Addr(cfg->rx_ring) | Eth_Addr(cfg->rx_buf)) & 3U) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    if (cfg->rx_bufs != NULL)
    {
        /* D-12: every table entry becomes a descriptor buffer; a NULL or misaligned one would let the DMA write anywhere */
        for (i = 0U; i < cfg->rx_count; i++)
        {
            if ((cfg->rx_bufs[i] == NULL) || ((Eth_Addr(cfg->rx_bufs[i]) & 3U) != 0U))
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
    if ((RCC->AHB1ENR & ETH_CLKS) != ETH_CLKS)
    {
        return SPL_ERR_STATE;
    }
    if ((RCC->AHB1RSTR & RCC_AHB1RSTR_ETHMACRST) != 0U)
    {
        return SPL_ERR_STATE; /* MAC held in reset: registers not writable */
    }
    if ((SYSCFG->PMC & SYSCFG_PMC_MII_RMII_SEL) == 0U)
    {
        return SPL_ERR_STATE; /* D-1: RMII only; ETH_SelectRmii first (F-01) */
    }
    /* D-6: Init never starts or stops a running MAC / DMA silently */
    if ((ETH->MACCR & (ETH_MACCR_TE | ETH_MACCR_RE)) != 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((ETH->DMAOMR & (ETH_DMAOMR_ST | ETH_DMAOMR_SR)) != 0U)
    {
        return SPL_ERR_STATE;
    }

    /* the handle is invalid from here until the reset has ended (a TIMEOUT leaves it invalid) */
    h->magic = 0U;
    h->running = 0U;
    /* F-03 / RM 33.6.1 step 1: software reset, one full write (only SR); it needs REF_CLK. Bounded wait (D-7,
     * ERR_CL_F4ETH_017: ST waited without limit and programmed registers with SR possibly still set). */
    ETH->DMABMR = ETH_DMABMR_SR;
    if (Eth_Wait(Eth_SrDone, cfg->poll_budget) != SPL_OK)
    {
        return SPL_ERR_TIMEOUT;
    }

    h->rings_stale = 0U;
    h->poll_budget = cfg->poll_budget;
    h->f12_loops = Eth_F12Loops(cfg->hclk_hz);
    h->mdc_cr = Eth_MdcCode(cfg->hclk_hz);
    h->tx_ring = cfg->tx_ring;
    h->tx_count = cfg->tx_count;
    h->rx_ring = cfg->rx_ring;
    h->rx_count = cfg->rx_count;
    h->rx_buf = cfg->rx_buf;
    h->rx_buf_size = cfg->rx_buf_size;
    h->rx_bufs = cfg->rx_bufs;
    /* D-5 (revised): the offload choice is fixed per ETH_Init; every later MACCR / DMAOMR write uses these base values */
    h->rx_ipc = ((cfg->offload & ETH_OFFLOAD_RX_CSUM) != 0U) ? 1U : 0U;
    h->tx_cic = ((cfg->offload & ETH_OFFLOAD_TX_CSUM) != 0U) ? TDES0_CIC_FULL : 0U;
    h->maccr_base = ETHP_MACCR_BASE | ((h->rx_ipc != 0U) ? ETH_MACCR_IPCO : 0U);
    h->dmaomr_base = ETHP_DMAOMR_BASE | ((h->rx_ipc != 0U) ? ETHP_DMAOMR_DTCEFD : 0U);

    /* F-02 order, one full write per register (Ortak kurallar). ERRATA ES0182 2.16.6: DMABMR (EDFE) is written a second
     * time after the SR write: the delay keeps the two writes apart. */
    Eth_F12Delay(h->f12_loops);
    ETH->DMABMR = ETHP_DMABMR_VALUE;
    ETH->DMAIER = 0U;
    Eth_ResetRings(h);
    /* MAC address 0: high word first, the low word write completes the update (RM 33.8.1 MACA0HR / MACA0LR) */
    ETH->MACA0HR = ((uint32_t)cfg->mac[5] << 8U) | (uint32_t)cfg->mac[4];
    ETH->MACA0LR = ((uint32_t)cfg->mac[3] << 24U) | ((uint32_t)cfg->mac[2] << 16U) | ((uint32_t)cfg->mac[1] << 8U) |
                   (uint32_t)cfg->mac[0];
    ETH->MACFFR = Eth_FilterBits(cfg->flags);
    /* reset speed (10 Mbit/s half duplex) until ETH_SetLink: no silent 100M FD default (ERR_CL_F4ETH_003 / 004) */
    ETH->MACCR = h->maccr_base;
    /* F-02: DMAOMR "should be the last CSR to be written as part of DMA initialization"; ST / SR stay 0 (D-6) */
    ETH->DMAOMR = h->dmaomr_base;
    h->magic = ETH_MAGIC;
    return SPL_OK;
}

SPL_Status ETH_Start(ETH_Handle *h)
{
    if (h == NULL)
    {
        return SPL_ERR_PARAM;
    }
    if ((h->magic != ETH_MAGIC) || (h->running != 0U) || (h->rings_stale != 0U))
    {
        return SPL_ERR_STATE; /* rings_stale: ETH_Stop timed out, the DMA position is unknown: ETH_Init first */
    }
    /* F-19 (board 2026-12-01): a DMASR.TUS left by ETH_Stop keeps the Tx DMA suspended: poll demands are ignored until TUS
     * is cleared (frames queued after the restart stay OWN = 1 for good). Cleared with TBUS before the DMA starts; W1C, the
     * summary bits and every other status bit are left as they are. */
    ETH->DMASR = ETH_DMASR_TUS | ETH_DMASR_TBUS;
    /* ERRATA ES0182 2.16.6: the MACCR write of ETH_Init / ETH_SetLink / ETH_Stop may have been the last instruction
     * before this call; TE / RE are impacted bits */
    Eth_F12Delay(h->f12_loops);
    /* E03: one write; only FES / DM are taken from the register (set by ETH_SetLink) */
    ETH->MACCR = (ETH->MACCR & ETHP_MACCR_LINK) | h->maccr_base | ETH_MACCR_TE | ETH_MACCR_RE;
    /* ERRATA ES0182 2.16.6: DMAOMR was last written by ETH_Init or ETH_Stop */
    Eth_F12Delay(h->f12_loops);
    /* E03: one full write; RM 33.6.1 step 7 */
    ETH->DMAOMR = h->dmaomr_base | ETH_DMAOMR_ST | ETH_DMAOMR_SR;
    ETH->DMARPDR = 0U; /* F-07: any value; the Rx DMA re-reads its current descriptor */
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
    /* E04 order (ERR_CL_F4ETH_012 / 058 / 059: ST flushed the Tx FIFO before the frame was sent and the FIFO was empty).
     * ERRATA ES0182 2.16.6: DMAOMR and MACCR were last written by ETH_Start */
    Eth_F12Delay(h->f12_loops);
    /* (1) stop the Tx DMA; one full write, SR still 1 */
    ETH->DMAOMR = h->dmaomr_base | ETH_DMAOMR_SR;
    /* (2) Tx DMA stopped (RM DMAOMR.ST: effective after the current frame; F-20: suspended is not idle) */
    st = Eth_Wait(Eth_TxDmaIdle, h->poll_budget);
    /* (3) Tx path idle: FIFO empty, FIFO read controller and MAC transmitter idle (F-11, F-13) */
    if (st == SPL_OK)
    {
        st = Eth_Wait(Eth_TxFifoEmpty, h->poll_budget);
    }
    /* (4) MAC transmitter and receiver off, one write; written also after a timeout (the MAC must stop anyway) */
    ETH->MACCR = (ETH->MACCR & ETHP_MACCR_LINK) | h->maccr_base;
    /* (5) Rx FIFO drained to memory */
    if (st == SPL_OK)
    {
        st = Eth_Wait(Eth_RxFifoEmpty, h->poll_budget);
    }
    /* (6) stop the Rx DMA; ERRATA ES0182 2.16.6: second DMAOMR write of this call */
    Eth_F12Delay(h->f12_loops);
    ETH->DMAOMR = h->dmaomr_base;
    /* (7) ERRATA ES0182 2.16.3 (F-13): flush only with the Tx path idle (TFNE, TFWA, TFRS, MTFCS, MMTEA = 0), read right
     * before the flush. F-10: DMAOMR is not written
     * again until FTF has cleared (ERR_CL_F4ETH_011 / 058). */
    if (st == SPL_OK)
    {
        if (Eth_TxFifoEmpty() == 0U)
        {
            st = SPL_ERR_TIMEOUT;
        }
        else
        {
            Eth_F12Delay(h->f12_loops);
            ETH->DMAOMR = h->dmaomr_base | ETH_DMAOMR_FTF;
            st = Eth_Wait(Eth_FlushDone, h->poll_budget);
        }
    }
    /* (8) the rings are rewritten only with both DMA processes stopped (RM DMARDLAR / DMATDLAR) */
    if (st == SPL_OK)
    {
        st = Eth_Wait(Eth_DmaStopped, h->poll_budget);
    }
    h->running = 0U;
    if (st != SPL_OK)
    {
        /* a DMA process may still own descriptors: the rings are not touched, ETH_Start is refused until ETH_Init */
        h->rings_stale = 1U;
        return st;
    }
    Eth_ResetRings(h); /* queued Tx frames and unread Rx frames are dropped; the DMA restarts at the list base */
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
    /* ERRATA ES0182 2.16.6: a fixed delay, not a wait (E16: no wait for a flag) */
    Eth_F12Delay(h->f12_loops);
    /* F-10: DMAOMR is not written while FTF is set; FTF is only set by ETH_Stop step (7), after ST and SR were cleared */
    if ((ETH->DMAOMR & ETH_DMAOMR_FTF) == 0U)
    {
        ETH->DMAOMR = h->dmaomr_base;
    }
    ETH->MACCR = (ETH->MACCR & ETHP_MACCR_LINK) | h->maccr_base;
    h->running = 0U;
    h->magic = 0U; /* the next call must be ETH_Init (software reset) */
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
    if ((ETH->MACCR & (ETH_MACCR_TE | ETH_MACCR_RE)) != 0U)
    {
        return SPL_ERR_STATE;
    }
    if ((ETH->DMAOMR & (ETH_DMAOMR_ST | ETH_DMAOMR_SR)) != 0U)
    {
        return SPL_ERR_STATE;
    }
    cr = h->maccr_base;
    if (speed_mbps == 100U)
    {
        cr |= ETH_MACCR_FES;
    }
    if (full_duplex != 0U)
    {
        cr |= ETH_MACCR_DM;
    }
    /* ERRATA ES0182 2.16.6: FES / DM are impacted bits; MACCR may have been written just before (Init, Stop, SetLink) */
    Eth_F12Delay(h->f12_loops);
    /* E05: one write. TE / RE are 0 (checked above), so the full value is BASE | FES | DM (ERR_CL_F4ETH_004: speed only from
     * the caller, never a default; IPCO kept from ETH_Init) */
    ETH->MACCR = cr;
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
        return SPL_ERR_PARAM; /* ERR_CL_F4ETH_008: 0..31 both */
    }
    if (h->magic != ETH_MAGIC)
    {
        return SPL_ERR_STATE;
    }
    /* RM MACMIIAR.MB: "should read a logic 0 before writing to ETH_MACMIIAR and ETH_MACMIIDR" (ERR_CL_F4ETH_006) */
    if ((ETH->MACMIIAR & ETH_MACMIIAR_MB) != 0U)
    {
        return SPL_BUSY;
    }
    /* one full write: PA, MR, CR, MW = 0, MB = 1 */
    ETH->MACMIIAR = (phy << ETHP_MDIO_PA_POS) | (reg << ETHP_MDIO_MR_POS) | h->mdc_cr | ETH_MACMIIAR_MB;
    if (Eth_Wait(Eth_MdioIdle, h->poll_budget) != SPL_OK)
    {
        return SPL_ERR_TIMEOUT; /* *val not written (ERR_CL_F4ETH_007: ST returned 0 as if read) */
    }
    *val = (uint16_t)(ETH->MACMIIDR & ETH_MACMIIDR_MD);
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
    if ((ETH->MACMIIAR & ETH_MACMIIAR_MB) != 0U)
    {
        return SPL_BUSY; /* nothing written (ERR_CL_F4ETH_006) */
    }
    /* data first: MACMIIDR must be valid when MB is set (RM 33.8.1) */
    ETH->MACMIIDR = (uint32_t)val;
    ETH->MACMIIAR = (phy << ETHP_MDIO_PA_POS) | (reg << ETHP_MDIO_MR_POS) | h->mdc_cr | ETH_MACMIIAR_MW | ETH_MACMIIAR_MB;
    return Eth_Wait(Eth_MdioIdle, h->poll_budget);
}

/* E08 / E18 after their PARAM checks: buf2 / len2 are NULL / 0 for a one-buffer frame */
static SPL_Status Eth_Submit(ETH_Handle *h, const uint8_t *buf, uint32_t len, const uint8_t *buf2, uint32_t len2)
{
    ETH_Desc *d;
    uint32_t d0;

    if ((h->magic != ETH_MAGIC) || (h->running == 0U))
    {
        return SPL_ERR_STATE;
    }
    /* a finished but not reclaimed descriptor still carries the caller's buffer: not reused before ETH_TxReclaim */
    if (h->tx_used >= h->tx_count)
    {
        return SPL_WOULD_BLOCK;
    }
    d = &h->tx_ring[h->tx_head];
    if ((d->d0 & TDES0_OWN) != 0U)
    {
        return SPL_WOULD_BLOCK; /* E08 / ERR_CL_F4ETH_056: never write a descriptor the DMA owns */
    }
    /* E08: TDES2 (buffer; also the cookie returned by ETH_TxReclaim: the DMA writes TDES2 only for time stamps, TTSE = 0),
     * TDES1 = TBS1 by assignment (ERR_CL_F4ETH_054: ST OR-ed the new size onto the old one), TBS2 = 0 */
    d->d2 = Eth_Addr(buf);
    d->d3 = Eth_Addr(buf2); /* E18: buffer 2 (ring mode); 0 with TBS2 = 0 for a one-buffer frame */
    d->d1 = len | (len2 << ETHP_TDES1_TBS2_POS);
    __DMB();
    /* one write, OWN set together with the control bits after the buffer fields (ERR_CL_F4ETH_055); CIC = 11 only with
     * ETH_OFFLOAD_TX_CSUM, else 0 (D-5, ERR_CL_F4ETH_053: ST set CIC from a global without the matching MAC setup),
     * DC = DP = 0 (MAC adds CRC and pad), FS / LS from RM F-04 (ERR_CL_F4ETH_052) */
    d0 = TDES0_OWN | TDES0_IC | TDES0_LS | TDES0_FS | h->tx_cic;
    if (h->tx_head == (h->tx_count - 1U))
    {
        d0 |= TDES0_TER; /* the write-back clears every control bit (RM TDES0): TER is written again on every use */
    }
    d->d0 = d0;
    __DSB();
    /* F-07: a poll demand on every submit, whatever TBUS shows (ERR_CL_F4ETH_057: ST woke the Tx DMA only when it read
     * TBUS = 1, so a TBUS cleared by an ISR or a suspend after an underflow left the frame queued forever) */
    ETH->DMATPDR = 0U;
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
    return Eth_Submit(h, buf, len, (const uint8_t *)0, 0U);
}

SPL_Status ETH_TxSubmit2(ETH_Handle *h, const uint8_t *buf, uint32_t len, const uint8_t *buf2, uint32_t len2)
{
    if ((h == NULL) || (buf == NULL) || (buf2 == NULL))
    {
        return SPL_ERR_PARAM;
    }
    /* each part at least one byte (TBS1 = 0 would make the DMA skip buffer 1); the sum is a whole frame, so each part is
     * also below the 13-bit TBS1 / TBS2 limit */
    if ((len == 0U) || (len2 == 0U) || (len > ETH_FRAME_MAX) || (len2 > ETH_FRAME_MAX) || ((len + len2) < ETH_FRAME_MIN) ||
        ((len + len2) > ETH_FRAME_MAX))
    {
        return SPL_ERR_PARAM;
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
    /* RATIONALE: OWN = 0 was read; the DMB keeps the TDES2 read after it */
    __DMB();
    *buf = (const uint8_t *)(uintptr_t)h->tx_ring[h->tx_tail].d2;
    *status = d0;
    h->tx_tail = Eth_NextIndex(h->tx_tail, h->tx_count);
    h->tx_used--;
    return ((d0 & ETH_TDES0_ES) != 0U) ? SPL_ERR_HW : SPL_OK;
}

/* E20: the empty-poll cost of a service loop drops to one handle check and one descriptor read (no DMB: a 1 is only a
 * hint, ETH_RxPoll reads the descriptor again behind its own barrier) */
uint32_t ETH_RxReady(const ETH_Handle *h)
{
    if ((h == NULL) || (h->magic != ETH_MAGIC) || (h->running == 0U) || (h->rx_held != 0U))
    {
        return 0U;
    }
    return ((h->rx_ring[h->rx_next].d0 & RDES0_OWN) == 0U) ? 1U : 0U;
}

/* E21: same for the Tx side (ETH_TxReclaim reads the descriptor again behind its own barrier) */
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
    /* RATIONALE: OWN = 0 was read, the DMA has written the frame and RDES0. The caller reads the buffer next, an address that
     * does not depend on d0; the DMB keeps those reads after the OWN check. */
    __DMB();
    fl = (d0 & ETH_RDES0_FL_MASK) >> ETH_RDES0_FL_POS;
    es = d0 & ETH_RDES0_ES;
    if ((es != 0U) && (Eth_CsumOnlyError(h, d0, h->rx_ring[h->rx_next].d4) != 0U))
    {
        es = 0U; /* F-18: checksum error only; delivered, ETH_RxGetCsum answers BAD (the caller decides) */
    }
    h->rx_cur = Eth_RxBuf(h, h->rx_next);
    *buf = h->rx_cur;
    *status = d0;
    h->rx_held = 1U;
    h->rx_swapped = 0U;
    /* E10 (ERR_CL_F4ETH_050, F-05, F-06, F-15): FL is valid only with LS = 1 and DE = 0; a frame truncated by a full ring
     * ends with DE = 1, LS = 1; ES covers CRC / receive / watchdog / overflow / late collision / giant errors; ERRATA ES0182
     * 2.16.11: a giant error frame may still be delivered, so FL is range checked. One descriptor = one frame (D-1). */
    if ((es != 0U) || ((d0 & ETH_RDES0_DE) != 0U) || ((d0 & (ETH_RDES0_FS | ETH_RDES0_LS)) != (ETH_RDES0_FS | ETH_RDES0_LS)) ||
        (fl < ETH_RX_FL_MIN) || (fl > ETH_RX_FL_MAX))
    {
        *len = 0U;
        return SPL_ERR_HW;
    }
    /* APCS = 0 and CSTF = 0: FL always counts the 4 CRC bytes; fl >= 64 so no underflow (ERR_CL_F4ETH_063) */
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
    /* running = 0 with a frame held happens only after an ETH_Stop timeout (rings_stale): the rings are not touched then */
    if ((h->magic != ETH_MAGIC) || (h->running == 0U) || (h->rx_held == 0U))
    {
        return SPL_ERR_STATE;
    }
    i = h->rx_next;
    d = &h->rx_ring[i];
    /* E11: buffer fields rewritten (RDES1, RDES2), __DMB, then RDES0 = OWN alone in one write */
    d->d1 = (h->rx_buf_size & RDES1_RBS1_MASK) | ((i == (h->rx_count - 1U)) ? RDES1_RER : 0U);
    d->d2 = Eth_Addr(Eth_RxBuf(h, i));
    __DMB();
    d->d0 = RDES0_OWN;
    __DSB();
    /* F-07: always; a suspended Rx DMA (ring was full, RBUS) resumes */
    ETH->DMARPDR = 0U;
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
    /* RATIONALE: a second swap of the same frame would drop the first replacement from the table without giving it back
     * (lost buffer); no table means the descriptor buffers are the fixed array (nothing to swap) */
    if ((h->magic != ETH_MAGIC) || (h->running == 0U) || (h->rx_bufs == NULL) || (h->rx_held == 0U) ||
        (h->rx_swapped != 0U))
    {
        return SPL_ERR_STATE;
    }
    /* E19: the descriptor is still the software's (held); ETH_RxRelease writes RDES2 from the table */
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
    /* E17, RM 33.6.8 RDES4 (valid with ESA and LS). RATIONALE: OK also requires type 0x0800 (ES0182 2.16.9: a forwarded
     * control frame may look like a checked IP frame); IPHE counts only for an IP frame (IPV4PR / IPV6PR). */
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
            /* not checked by the engine (IPv6, bypassed, other payload): the software checks */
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
    *flags = ETH->DMASR;
    return SPL_OK;
}

SPL_Status ETH_ClearDmaStatus(uint32_t mask)
{
    if ((mask & ~ETHP_DMASR_W1C) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    /* E13: rc_w1, the mask itself is written; a read-modify-write would clear every pending bit */
    ETH->DMASR = mask;
    return SPL_OK;
}

static uint32_t Eth_IerValue(uint32_t sources)
{
    uint32_t ier = sources;

    if ((sources & ETHP_NIS_SOURCES) != 0U)
    {
        ier |= ETH_DMAIER_NISE;
    }
    if ((sources & ETHP_AIS_SOURCES) != 0U)
    {
        ier |= ETH_DMAIER_AISE;
    }
    return ier;
}

SPL_Status ETH_IrqEnable(uint32_t mask)
{
    if ((mask & ~ETH_DMA_IRQ_MASK) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    ETH->DMAIER = Eth_IerValue((ETH->DMAIER & ETH_DMA_IRQ_MASK) | mask);
    return SPL_OK;
}

SPL_Status ETH_IrqDisable(uint32_t mask)
{
    if ((mask & ~ETH_DMA_IRQ_MASK) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    ETH->DMAIER = Eth_IerValue((ETH->DMAIER & ETH_DMA_IRQ_MASK) & ~mask);
    return SPL_OK;
}

SPL_Status ETH_SetRxFilter(uint32_t flags)
{
    if ((flags & ~ETH_FLAG_MASK) != 0U)
    {
        return SPL_ERR_PARAM;
    }
    /* ERRATA ES0182 2.16.6: MACFFR (whole register impacted) may have been written by ETH_Init just before; no handle here,
     * so the delay is sized for the highest HCLK (>= 2 us at every valid HCLK) */
    Eth_F12Delay(Eth_F12Loops(ETH_HCLK_MAX));
    ETH->MACFFR = Eth_FilterBits(flags);
    return SPL_OK;
}
