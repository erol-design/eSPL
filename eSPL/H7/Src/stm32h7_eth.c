/* ETH driver, v0.12 (Docs/v0.12_ETH_CONTRACT.md). RMII, one queue, normal descriptors. No static state: the rings and the
 * indices live in the caller's ETH_Handle. Classes (METHOD 1.12): argument checks and the STATE checks on software state (clock
 * enables, EPIS, TE / RE / ST / SR as set by this driver, the handle) are SPL_REQUIRE (FULL only); answers that report hardware
 * state (MDIO busy, descriptor ownership, frame / DMA error bits) and SPL_ERR_TIMEOUT are plain returns. Waits are bounded by
 * the caller's poll_budget. */
#define SPL_LIBRARY_BUILD 1
#include <stddef.h>
#include "stm32h7_eth.h"

#define ETH_MAGIC 0x45544831UL /* "ETH1" */

#define ETH_CLKS (RCC_AHB1ENR_ETH1MACEN | RCC_AHB1ENR_ETH1TXEN | RCC_AHB1ENR_ETH1RXEN)
#define ETH_EPIS_RMII (4UL << SYSCFG_PMCR_EPIS_SEL_Pos)

/* TDES2 / TDES3 read format (RM Tables 569, 570) */
#define TDES2_IOC 0x80000000UL
#define TDES2_B1L_MASK 0x00003FFFUL
#define TDES3_OWN 0x80000000UL
#define TDES3_FD 0x20000000UL
#define TDES3_LD 0x10000000UL
#define TDES3_FL_MASK 0x00007FFFUL
#define TDES3_ES 0x00008000UL
#define TDES3_CIC_FULL 0x00030000UL /* CIC = 11: IP header + payload checksum incl. pseudo-header (RM Table 570) */
/* RDES3 read / write-back format (RM Tables 582, 586) */
#define RDES3_OWN 0x80000000UL
#define RDES3_IOC 0x40000000UL
#define RDES3_BUF1V 0x01000000UL
#define RDES3_CTXT 0x40000000UL
#define RDES3_FD 0x20000000UL
#define RDES3_LD 0x10000000UL
#define RDES3_ES 0x00008000UL
#define RDES3_PL_MASK 0x00007FFFUL
#define RDES3_RS1V 0x04000000UL /* RDES1 status valid (write-back) */
/* RDES1 write-back (RM0433 Table 584) */
#define RDES1_PT_MASK 0x00000007UL
#define RDES1_PT_UDP 1UL
#define RDES1_PT_TCP 2UL
#define RDES1_PT_ICMP 3UL
#define RDES1_IPHE 0x00000008UL
#define RDES1_IPV4 0x00000010UL
#define RDES1_IPV6 0x00000020UL
#define RDES1_IPCB 0x00000040UL
#define RDES1_IPCE 0x00000080UL

#define ETH_MACCR_RESERVED_KEEP 0x00008000UL /* bit 15: reserved, reset value 1 (RM): read-modify-write keeps it */
#define ETH_DMACIER_SRC_MASK (ETH_DMA_IRQ_MASK)
#define ETH_DMACIER_SUMMARY (ETH_DMACIER_NIE | ETH_DMACIER_AIE)
#define ETH_HCLK_MIN 20000000UL
#define ETH_HCLK_MAX 300000000UL
#define ETH_PBL_32 32UL
#define ETH_MDIO_CR_POS 8U
#define ETH_MDIO_CR_MASK (0xFUL << ETH_MDIO_CR_POS)
#define ETH_DMA_STATE_MASK 0xFUL

/* Q-020 4a: sources of the sticky DMACSR summaries (RM0433 58.11.2 ETH_DMACSR NIS / AIS,
 * ETH_DMACIER NIE / AIE; the DMACIER enable bits sit at the DMACSR source positions) */
#define ETH_DMA_NORMAL (ETH_DMA_TI | ETH_DMA_TBU | ETH_DMA_RI | ETH_DMA_ERI)
#define ETH_DMA_ABNORMAL                                                                           \
    (ETH_DMA_TPS | ETH_DMA_RBU | ETH_DMA_RPS | ETH_DMA_RWT | ETH_DMA_ETI | ETH_DMA_FBE |           \
     ETH_DMA_CDE)

/* DMADSR.TPS / RPS process states: 0 stopped, 6 suspended are the idle ones (RM 58.11.2) */
#define ETH_TPS_STOPPED 0UL
#define ETH_TPS_SUSPENDED 6UL

static uint32_t Eth_Addr(const void *p)
{
    return (uint32_t)(uintptr_t)p;
}

/* 1 when the byte ranges [a, a + alen) and [b, b + blen) share no byte (half-open, 64-bit sums; M460-008 propagation) */
static uint32_t Eth_Apart(const void *a, uint64_t alen, const void *b, uint64_t blen)
{
    const uint64_t a0 = (uint64_t)(uintptr_t)a;
    const uint64_t b0 = (uint64_t)(uintptr_t)b;

    return (((a0 + alen) <= b0) || ((b0 + blen) <= a0)) ? 1U : 0U;
}

/* 1 when the Tx ring, the Rx ring, the Rx buffer pool and the Tx cookie array share no byte: the DMA writes descriptors
 * back into its rings and frames into the pool, the driver writes cookies (M460-008 propagation, WORK_QUEUE Q-011) */
static uint32_t Eth_BlocksApart(const ETH_Config *cfg)
{
    const uint64_t tx_len = (uint64_t)cfg->tx_count * sizeof(ETH_Desc);
    const uint64_t rx_len = (uint64_t)cfg->rx_count * sizeof(ETH_Desc);
    const uint64_t buf_len = (uint64_t)cfg->rx_count * (uint64_t)cfg->rx_buf_size;
    const uint64_t ck_len = (uint64_t)cfg->tx_count * sizeof(cfg->tx_cookie[0]);

    return Eth_Apart(cfg->tx_ring, tx_len, cfg->rx_ring, rx_len) & Eth_Apart(cfg->tx_ring, tx_len, cfg->rx_buf, buf_len) &
           Eth_Apart(cfg->rx_ring, rx_len, cfg->rx_buf, buf_len) & Eth_Apart(cfg->tx_cookie, ck_len, cfg->tx_ring, tx_len) &
           Eth_Apart(cfg->tx_cookie, ck_len, cfg->rx_ring, rx_len) & Eth_Apart(cfg->tx_cookie, ck_len, cfg->rx_buf, buf_len);
}

/* MDC divider code (CR field) for the eth_hclk range, MDC <= 2.5 MHz (RM Table 560) */
static uint32_t Eth_MdcCode(uint32_t hclk)
{
    uint32_t cr;

    if (hclk < 35000000UL)
    {
        cr = 2U; /* /16 */
    }
    else if (hclk < 60000000UL)
    {
        cr = 3U; /* /26 */
    }
    else if (hclk < 100000000UL)
    {
        cr = 0U; /* /42 */
    }
    else if (hclk < 150000000UL)
    {
        cr = 1U; /* /62 */
    }
    else if (hclk < 250000000UL)
    {
        cr = 4U; /* /102 */
    }
    else
    {
        cr = 5U; /* /124 */
    }
    return cr;
}

static void Eth_ArmRx(const ETH_Handle *h, uint32_t i)
{
    ETH_Desc *d = &h->rx_ring[i];

    d->d0 = Eth_Addr(&h->rx_buf[i * h->rx_buf_size]);
    d->d1 = 0U;
    d->d2 = 0U;
    __DSB();
    d->d3 = RDES3_OWN | RDES3_IOC | RDES3_BUF1V;
}

static uint32_t Eth_NextIndex(uint32_t i, uint32_t count)
{
    uint32_t n = i + 1U;

    return (n >= count) ? 0U : n;
}

/* rings and indices to the start state: Tx empty, Rx all armed (OWN last); the DMA list registers are rewritten (allowed only
 * while the DMA is stopped: after the software reset or at the end of ETH_Stop) */
static void Eth_ResetRings(ETH_Handle *h)
{
    uint32_t i;

    h->tx_head = 0U;
    h->tx_tail = 0U;
    h->tx_used = 0U;
    h->rx_next = 0U;
    h->rx_held = 0U;
    for (i = 0U; i < h->tx_count; i++)
    {
        h->tx_ring[i].d0 = 0U;
        h->tx_ring[i].d1 = 0U;
        h->tx_ring[i].d2 = 0U;
        h->tx_ring[i].d3 = 0U;
        h->tx_cookie[i] = NULL;
    }
    for (i = 0U; i < h->rx_count; i++)
    {
        Eth_ArmRx(h, i);
    }
    __DSB();
    ETH->DMACTDLAR = Eth_Addr(h->tx_ring);
    ETH->DMACRDLAR = Eth_Addr(h->rx_ring);
    ETH->DMACTDTPR = Eth_Addr(h->tx_ring);
    ETH->DMACRDTPR = Eth_Addr(&h->rx_ring[h->rx_count - 1U]);
}

SPL_Status ETH_SelectRmii(void)
{
    SPL_REQUIRE((RCC->APB4ENR & RCC_APB4ENR_SYSCFGEN) != 0U, SPL_ERR_STATE);
    SPL_REQUIRE((RCC->AHB1ENR & ETH_CLKS) == 0U, SPL_ERR_STATE);
    SYSCFG->PMCR = (SYSCFG->PMCR & ~SYSCFG_PMCR_EPIS_SEL_Msk) | ETH_EPIS_RMII;
    return SPL_OK;
}

SPL_Status ETH_Init(ETH_Handle *h, const ETH_Config *cfg)
{
    uint32_t budget;

    SPL_REQUIRE((h != NULL) && (cfg != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->mac[0] & 1U) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(((uint32_t)cfg->mac[0] | (uint32_t)cfg->mac[1] | (uint32_t)cfg->mac[2] | (uint32_t)cfg->mac[3] | (uint32_t)cfg->mac[4] | (uint32_t)cfg->mac[5]) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->hclk_hz >= ETH_HCLK_MIN) && (cfg->hclk_hz <= ETH_HCLK_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE(cfg->poll_budget > 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->tx_ring != NULL) && (cfg->tx_cookie != NULL) && (cfg->rx_ring != NULL) && (cfg->rx_buf != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->tx_count >= ETH_RING_MIN) && (cfg->tx_count <= ETH_RING_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->rx_count >= ETH_RING_MIN) && (cfg->rx_count <= ETH_RING_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->rx_buf_size >= ETH_RXBUF_MIN) && (cfg->rx_buf_size <= ETH_RXBUF_MAX) && ((cfg->rx_buf_size & 3U) == 0U),
                SPL_ERR_PARAM);
    SPL_REQUIRE(((Eth_Addr(cfg->tx_ring) | Eth_Addr(cfg->rx_ring) | Eth_Addr(cfg->rx_buf)) & 3U) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE(Eth_BlocksApart(cfg) != 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->flags & ~ETH_FLAG_MASK) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((cfg->offload & ~ETH_OFFLOAD_MASK) == 0U, SPL_ERR_PARAM);
    SPL_REQUIRE((RCC->AHB1ENR & ETH_CLKS) == ETH_CLKS, SPL_ERR_STATE);
    SPL_REQUIRE((SYSCFG->PMCR & SYSCFG_PMCR_EPIS_SEL_Msk) == ETH_EPIS_RMII, SPL_ERR_STATE);
    SPL_REQUIRE((ETH->MACCR & (ETH_MACCR_TE | ETH_MACCR_RE)) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((ETH->DMACTCR & ETH_DMACTCR_ST) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((ETH->DMACRCR & ETH_DMACRCR_SR) == 0U, SPL_ERR_STATE);

    /* RM 58.9.1 step 1-2: software reset; it needs the PHY Tx / Rx clocks (REF_CLK) */
    ETH->DMAMR |= ETH_DMAMR_SWR;
    budget = cfg->poll_budget;
    while ((ETH->DMAMR & ETH_DMAMR_SWR) != 0U)
    {
        if (budget == 0U)
        {
            return SPL_ERR_TIMEOUT;
        }
        budget--;
    }

    /* handle */
    h->magic = ETH_MAGIC;
    h->rings_stale = 0U;
    h->running = 0U;
    h->poll_budget = cfg->poll_budget;
    h->tx_ring = cfg->tx_ring;
    h->tx_cookie = cfg->tx_cookie;
    h->tx_count = cfg->tx_count;
    h->rx_ring = cfg->rx_ring;
    h->rx_count = cfg->rx_count;
    h->rx_buf = cfg->rx_buf;
    h->rx_buf_size = cfg->rx_buf_size;
    h->tx_cic = ((cfg->offload & ETH_OFFLOAD_TX_CSUM) != 0U) ? TDES3_CIC_FULL : 0U;
    h->rx_ipc = ((cfg->offload & ETH_OFFLOAD_RX_CSUM) != 0U) ? 1U : 0U;
    Eth_ResetRings(h);

    /* DMA (RM 58.9.1 step 3-8): fixed burst + address aligned, arbitration fixed (Rx first), burst 32 beats */
    ETH->DMASBMR = ETH_DMASBMR_AAL | ETH_DMASBMR_FB;
    ETH->DMAMR = ETH_DMAMR_DA;
    ETH->DMACCR = 0U;
    ETH->DMACTDRLR = cfg->tx_count - 1U;
    ETH->DMACRDRLR = cfg->rx_count - 1U;
    ETH->DMACTCR = (ETH_PBL_32 << ETH_DMACTCR_TPBL_Pos);
    ETH->DMACRCR = (ETH_PBL_32 << ETH_DMACRCR_RPBL_Pos) | (cfg->rx_buf_size << ETH_DMACRCR_RBSZ_Pos);
    ETH->DMACIER = 0U;
    ETH->DMACSR = ETH_DMA_IRQ_MASK | ETH_DMA_AIS | ETH_DMA_NIS;

    /* MTL (step 1-2): store and forward both ways */
    ETH->MTLTQOMR = (ETH->MTLTQOMR & ~(ETH_MTLTQOMR_TSF | ETH_MTLTQOMR_TTC)) | ETH_MTLTQOMR_TSF;
    /* FINAL-001: with the receive checksum offload a frame with only a checksum error is delivered, not dropped
     * (DIS_TCP_EF, RM 58.5.5), so the software sees and counts it */
    ETH->MTLRQOMR = (ETH->MTLRQOMR & ~(ETH_MTLRQOMR_RSF | ETH_MTLRQOMR_RTC | ETH_MTLRQOMR_DISTCPEF)) | ETH_MTLRQOMR_RSF |
                    ((h->rx_ipc != 0U) ? ETH_MTLRQOMR_DISTCPEF : 0U);

    /* MAC (RM 58.9.3): address 0, filter, config (TE / RE stay clear until ETH_Start) */
    ETH->MACA0HR = ((uint32_t)cfg->mac[5] << 8U) | (uint32_t)cfg->mac[4];
    ETH->MACA0LR = ((uint32_t)cfg->mac[3] << 24U) | ((uint32_t)cfg->mac[2] << 16U) | ((uint32_t)cfg->mac[1] << 8U) | (uint32_t)cfg->mac[0];
    ETH->MACPFR = 0U;
    ETH->MACIER = 0U;
    ETH->MACCR = (ETH->MACCR & ETH_MACCR_RESERVED_KEEP) | ETH_MACCR_ACS | ETH_MACCR_CST | ETH_MACCR_DM | ETH_MACCR_FES |
                 ((h->rx_ipc != 0U) ? ETH_MACCR_IPC : 0U);
    ETH->MACMDIOAR = Eth_MdcCode(cfg->hclk_hz) << ETH_MDIO_CR_POS;
    return ETH_SetRxFilter(cfg->flags);
}

/* Q-020 4a: W1C of the DMACSR bits in mask, then of the NIS / AIS summary whose group has no
 * enabled source left set: RM0433 58.11.2 asks the software to clear the sticky summary each time
 * it clears a source that set it. A summary is written only when it reads 1. A source that sets
 * between the read and the summary write keeps its own bit. */
static void Eth_DmaClear(uint32_t mask)
{
    uint32_t csr;
    uint32_t left;
    uint32_t sum = 0U;

    ETH->DMACSR = mask;
    csr = ETH->DMACSR;
    left = csr & ETH->DMACIER;
    if ((left & ETH_DMA_NORMAL) == 0U)
    {
        sum |= ETH_DMA_NIS;
    }
    if ((left & ETH_DMA_ABNORMAL) == 0U)
    {
        sum |= ETH_DMA_AIS;
    }
    sum &= csr;
    if (sum != 0U)
    {
        ETH->DMACSR = sum;
    }
}

SPL_Status ETH_Start(ETH_Handle *h)
{
    SPL_REQUIRE(h != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(h->magic == ETH_MAGIC, SPL_ERR_STATE);
    SPL_REQUIRE(h->running == 0U, SPL_ERR_STATE);
    SPL_REQUIRE(h->rings_stale == 0U, SPL_ERR_STATE); /* ETH_Stop left the rings untouched: ETH_Init first */
    /* Q-020 4a: TPS / RPS (and the AIS they set) left by ETH_Stop would read "process stopped"
     * while running */
    Eth_DmaClear(ETH_DMA_TPS | ETH_DMA_RPS);
    ETH->DMACRCR |= ETH_DMACRCR_SR;
    ETH->DMACTCR |= ETH_DMACTCR_ST;
    ETH->MACCR |= ETH_MACCR_TE | ETH_MACCR_RE;
    h->running = 1U;
    return SPL_OK;
}

SPL_Status ETH_Stop(ETH_Handle *h)
{
    SPL_Status st = SPL_OK;
    uint32_t budget;
    uint32_t tps_end;

    SPL_REQUIRE(h != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(h->magic == ETH_MAGIC, SPL_ERR_STATE);
    SPL_REQUIRE(h->running != 0U, SPL_ERR_STATE);
    /* protection, every level (M460 F-02, WORK_QUEUE Q-005): the ring reset at the end would hand the held buffer back to
     * the DMA while the caller reads it. ETH_RxRelease first; nothing is written. */
    if (h->rx_held != 0U)
    {
        return SPL_ERR_STATE;
    }

    /* RM 58.9.5: Tx DMA off, wait for the Tx path to be idle */
    ETH->DMACTCR &= ~ETH_DMACTCR_ST;
    budget = h->poll_budget;
    for (;;)
    {
        uint32_t tps;

        tps = (ETH->DMADSR & ETH_DMADSR_TPS_Msk) >> ETH_DMADSR_TPS_Pos;
        if (((tps == ETH_TPS_STOPPED) || (tps == ETH_TPS_SUSPENDED)) && ((ETH->MTLTQDR & ETH_MTLTQDR_TRCSTS_Msk) != (1UL << ETH_MTLTQDR_TRCSTS_Pos)) &&
            ((ETH->MTLTQDR & ETH_MTLTQDR_TXQSTS) == 0U))
        {
            break;
        }
        if (budget == 0U)
        {
            st = SPL_ERR_TIMEOUT;
            break;
        }
        budget--;
    }
    /* MAC off, drain the Rx FIFO, Rx DMA off */
    ETH->MACCR &= ~(ETH_MACCR_TE | ETH_MACCR_RE);
    /* After a timeout no further wait is spent on the result: it is TIMEOUT and the Tx flush is skipped anyway. With the PHY
     * clock gone (cable pulled) a frame left in the Tx queue never leaves and a partial Rx frame never drains, so each
     * further wait would only spend another poll_budget (board 2026-12-01, cable pull under Tx load: Tx idle wait 202 ms +
     * flush precondition 161.6 ms = 363.6 ms; now one wait). */
    if (st == SPL_OK)
    {
        budget = h->poll_budget;
        while (((ETH->MTLRQDR & (ETH_MTLRQDR_PRXQ_Msk | ETH_MTLRQDR_RXQSTS_Msk)) != 0U))
        {
            if (budget == 0U)
            {
                st = SPL_ERR_TIMEOUT;
                break;
            }
            budget--;
        }
    }
    ETH->DMACRCR &= ~ETH_DMACRCR_SR;
    /* flush the Tx queue (errata 2.26.1 / 2.26.5: only with the Tx DMA stopped, MTLTQDR and MACDR all zero) */
    if (st == SPL_OK)
    {
        budget = h->poll_budget;
        while ((ETH->MTLTQDR != 0U) || (ETH->MACDR != 0U))
        {
            if (budget == 0U)
            {
                st = SPL_ERR_TIMEOUT;
                break;
            }
            budget--;
        }
    }
    if (st == SPL_OK)
    {
        ETH->MTLTQOMR |= ETH_MTLTQOMR_FTQ;
        budget = h->poll_budget;
        while ((ETH->MTLTQOMR & ETH_MTLTQOMR_FTQ) != 0U)
        {
            if (budget == 0U)
            {
                st = SPL_ERR_TIMEOUT;
                break;
            }
            budget--;
        }
    }
    h->running = 0U;
    /* The DMA list registers and descriptors may only be written with both DMA processes stopped (RM0433 58.9). After the
     * Rx stop wait below, a DMA that is still not stopped is never written to: rings_stale, ETH_Start refused until ETH_Init
     * (software reset); the rings are left untouched. The Rx stop is waited for only with the Tx DMA stopped / suspended:
     * otherwise the result is TIMEOUT + rings_stale whatever the Rx DMA does. */
    tps_end = (ETH->DMADSR & ETH_DMADSR_TPS_Msk) >> ETH_DMADSR_TPS_Pos;
    if ((tps_end == ETH_TPS_STOPPED) || (tps_end == ETH_TPS_SUSPENDED))
    {
        budget = h->poll_budget;
        while (((ETH->DMADSR & ETH_DMADSR_RPS_Msk) != 0U) && (budget != 0U))
        {
            budget--;
        }
    }
    tps_end = (ETH->DMADSR & ETH_DMADSR_TPS_Msk) >> ETH_DMADSR_TPS_Pos;
    if (((ETH->DMADSR & ETH_DMADSR_RPS_Msk) != 0U) || ((tps_end != ETH_TPS_STOPPED) && (tps_end != ETH_TPS_SUSPENDED)))
    {
        h->rings_stale = 1U; /* the handle stays valid (MDIO keeps working: the PHY link must stay readable), only ETH_Start is refused */
        return SPL_ERR_TIMEOUT;
    }
    Eth_ResetRings(h); /* frames still queued are dropped; the DMA would resume them at the next ETH_Start otherwise */
    return st;
}

SPL_Status ETH_Abort(ETH_Handle *h)
{
    SPL_REQUIRE(h != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(h->magic == ETH_MAGIC, SPL_ERR_STATE);
    ETH->MACCR &= ~(ETH_MACCR_TE | ETH_MACCR_RE);
    ETH->DMACTCR &= ~ETH_DMACTCR_ST;
    ETH->DMACRCR &= ~ETH_DMACRCR_SR;
    h->running = 0U;
    h->magic = 0U; /* the next call must be ETH_Init (software reset) */
    return SPL_OK;
}

SPL_Status ETH_SetLink(const ETH_Handle *h, uint32_t speed_mbps, uint32_t full_duplex)
{
    uint32_t cr;
    uint32_t was_full;

    SPL_REQUIRE(h != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((speed_mbps == 10U) || (speed_mbps == 100U), SPL_ERR_PARAM);
    SPL_REQUIRE(full_duplex <= 1U, SPL_ERR_PARAM);
    SPL_REQUIRE(h->magic == ETH_MAGIC, SPL_ERR_STATE);
    SPL_REQUIRE(h->running == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((ETH->MACCR & (ETH_MACCR_TE | ETH_MACCR_RE)) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((ETH->DMACTCR & ETH_DMACTCR_ST) == 0U, SPL_ERR_STATE);
    SPL_REQUIRE((ETH->DMACRCR & ETH_DMACRCR_SR) == 0U, SPL_ERR_STATE);
    cr = ETH->MACCR;
    was_full = ((cr & ETH_MACCR_DM) != 0U) ? 1U : 0U;
    /* errata 2.26.10: the FTQ flush of a full -> half duplex change is only allowed with MTLTQDR and MACDR zero (the same
     * precondition as the flush in ETH_Stop); checked before any write, a hardware state (plain if, every check level) */
    if ((was_full != 0U) && (full_duplex == 0U) && ((ETH->MTLTQDR != 0U) || (ETH->MACDR != 0U)))
    {
        return SPL_BUSY;
    }
    cr &= ~(ETH_MACCR_FES | ETH_MACCR_DM);
    if (speed_mbps == 100U)
    {
        cr |= ETH_MACCR_FES;
    }
    if (full_duplex != 0U)
    {
        cr |= ETH_MACCR_DM;
    }
    ETH->MACCR = cr;
    /* errata 2.26.20: at 10 Mbit/s RMII frames can be dropped (fake dribble + CRC error): forward error frames, the
     * receive path reports them (ES) */
    if (speed_mbps == 10U)
    {
        ETH->MTLRQOMR |= ETH_MTLRQOMR_FEP;
    }
    else
    {
        ETH->MTLRQOMR &= ~ETH_MTLRQOMR_FEP;
    }
    if ((was_full != 0U) && (full_duplex == 0U))
    {
        ETH->MTLTQOMR |= ETH_MTLTQOMR_FTQ; /* errata 2.26.10: TXQSTS stale after full -> half duplex */
    }
    return SPL_OK;
}

static SPL_Status Eth_MdioWait(const ETH_Handle *h)
{
    uint32_t budget = h->poll_budget;

    while ((ETH->MACMDIOAR & ETH_MACMDIOAR_MB) != 0U)
    {
        if (budget == 0U)
        {
            return SPL_ERR_TIMEOUT;
        }
        budget--;
    }
    return SPL_OK;
}

SPL_Status ETH_MdioRead(const ETH_Handle *h, uint32_t phy, uint32_t reg, uint16_t *val)
{
    SPL_Status st;

    SPL_REQUIRE((h != NULL) && (val != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE((phy <= 31U) && (reg <= 31U), SPL_ERR_PARAM);
    SPL_REQUIRE(h->magic == ETH_MAGIC, SPL_ERR_STATE);
    if ((ETH->MACMDIOAR & ETH_MACMDIOAR_MB) != 0U)
    {
        return SPL_BUSY;
    }
    ETH->MACMDIOAR = (ETH->MACMDIOAR & ETH_MDIO_CR_MASK) | (phy << ETH_MACMDIOAR_PA_Pos) | (reg << ETH_MACMDIOAR_RDA_Pos) |
                     ETH_MACMDIOAR_MOC_RD | ETH_MACMDIOAR_MB;
    st = Eth_MdioWait(h);
    if (st == SPL_OK)
    {
        *val = (uint16_t)(ETH->MACMDIODR & ETH_MACMDIODR_MD_Msk);
    }
    return st;
}

SPL_Status ETH_MdioWrite(const ETH_Handle *h, uint32_t phy, uint32_t reg, uint16_t val)
{
    SPL_REQUIRE(h != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((phy <= 31U) && (reg <= 31U), SPL_ERR_PARAM);
    SPL_REQUIRE(h->magic == ETH_MAGIC, SPL_ERR_STATE);
    if ((ETH->MACMDIOAR & ETH_MACMDIOAR_MB) != 0U)
    {
        return SPL_BUSY;
    }
    ETH->MACMDIODR = (uint32_t)val;
    ETH->MACMDIOAR = (ETH->MACMDIOAR & ETH_MDIO_CR_MASK) | (phy << ETH_MACMDIOAR_PA_Pos) | (reg << ETH_MACMDIOAR_RDA_Pos) |
                     ETH_MACMDIOAR_MOC_WR | ETH_MACMDIOAR_MB;
    return Eth_MdioWait(h);
}

SPL_Status ETH_TxSubmit(ETH_Handle *h, const uint8_t *buf, uint32_t len)
{
    ETH_Desc *d;

    SPL_REQUIRE((h != NULL) && (buf != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE((len >= 1U) && (len <= ETH_FRAME_MAX), SPL_ERR_PARAM);
    SPL_REQUIRE(h->magic == ETH_MAGIC, SPL_ERR_STATE);
    SPL_REQUIRE(h->running != 0U, SPL_ERR_STATE);
    if (h->tx_used >= (h->tx_count - 1U))
    {
        return SPL_WOULD_BLOCK;
    }
    d = &h->tx_ring[h->tx_head];
    h->tx_cookie[h->tx_head] = buf;
    d->d0 = Eth_Addr(buf);
    d->d1 = 0U;
    d->d2 = TDES2_IOC | (len & TDES2_B1L_MASK);
    __DSB();
    d->d3 = TDES3_OWN | TDES3_FD | TDES3_LD | h->tx_cic | (len & TDES3_FL_MASK);
    h->tx_head = Eth_NextIndex(h->tx_head, h->tx_count);
    h->tx_used++;
    __DSB();
    ETH->DMACTDTPR = Eth_Addr(&h->tx_ring[h->tx_head]);
    return SPL_OK;
}

SPL_Status ETH_TxReclaim(ETH_Handle *h, const uint8_t **buf, uint32_t *status)
{
    uint32_t d3;

    SPL_REQUIRE((h != NULL) && (buf != NULL) && (status != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(h->magic == ETH_MAGIC, SPL_ERR_STATE);
    if (h->tx_used == 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    d3 = h->tx_ring[h->tx_tail].d3;
    if ((d3 & TDES3_OWN) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    *buf = h->tx_cookie[h->tx_tail];
    *status = d3;
    h->tx_cookie[h->tx_tail] = NULL;
    h->tx_tail = Eth_NextIndex(h->tx_tail, h->tx_count);
    h->tx_used--;
    return ((d3 & TDES3_ES) != 0U) ? SPL_ERR_HW : SPL_OK;
}

SPL_Status ETH_RxPoll(ETH_Handle *h, uint8_t **buf, uint32_t *len, uint32_t *status)
{
    uint32_t d3;
    uint32_t pl;
    SPL_Status st = SPL_OK;

    SPL_REQUIRE((h != NULL) && (buf != NULL) && (len != NULL) && (status != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(h->magic == ETH_MAGIC, SPL_ERR_STATE);
    SPL_REQUIRE(h->running != 0U, SPL_ERR_STATE);
    SPL_REQUIRE(h->rx_held == 0U, SPL_ERR_STATE);
    d3 = h->rx_ring[h->rx_next].d3;
    if ((d3 & RDES3_OWN) != 0U)
    {
        return SPL_WOULD_BLOCK;
    }
    /* RATIONALE: OWN = 0 was read, so the DMA has written the frame and the write-back words. The caller reads the buffer
     * next; its address does not depend on d3, and ARMv7-M lets loads from Normal memory (the non-cacheable DMA region
     * included) be reordered or speculated ahead of this read. The DMB keeps every later read after the OWN check (the
     * Rx side counterpart of the __DSB before OWN in ETH_TxSubmit / Eth_ArmRx). */
    __DMB();
    pl = d3 & RDES3_PL_MASK;
    *buf = &h->rx_buf[h->rx_next * h->rx_buf_size];
    *len = pl;
    *status = d3;
    h->rx_held = 1U;
    /* RDES3.ES (RM0433 Table 586) is the OR of DE, RE, OE, RWT, GP and CE: the giant-packet bit GP (errata 2.26.4 handling) is
     * therefore already an error here, no separate GP test is needed */
    if (((d3 & (RDES3_FD | RDES3_LD)) != (RDES3_FD | RDES3_LD)) || ((d3 & (RDES3_CTXT | RDES3_ES)) != 0U) || (pl > h->rx_buf_size))
    {
        st = SPL_ERR_HW;
    }
    return st;
}

SPL_Status ETH_RxRelease(ETH_Handle *h)
{
    SPL_REQUIRE(h != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE(h->magic == ETH_MAGIC, SPL_ERR_STATE);
    SPL_REQUIRE(h->rx_held != 0U, SPL_ERR_STATE);
    Eth_ArmRx(h, h->rx_next);
    __DSB();
    /* the DMA owns [current, tail): the tail is the descriptor just released (a full ring would look empty) */
    ETH->DMACRDTPR = Eth_Addr(&h->rx_ring[h->rx_next]);
    h->rx_next = Eth_NextIndex(h->rx_next, h->rx_count);
    h->rx_held = 0U;
    return SPL_OK;
}

SPL_Status ETH_RxGetCsum(const ETH_Handle *h, uint32_t *result)
{
    uint32_t d1;
    uint32_t d3;
    uint32_t pt;
    uint32_t r = ETH_RXCSUM_NONE;

    SPL_REQUIRE((h != NULL) && (result != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE(h->magic == ETH_MAGIC, SPL_ERR_STATE);
    SPL_REQUIRE(h->rx_held != 0U, SPL_ERR_STATE);
    d3 = h->rx_ring[h->rx_next].d3;
    d1 = h->rx_ring[h->rx_next].d1;
    pt = d1 & RDES1_PT_MASK;
    if ((h->rx_ipc != 0U) && ((d3 & (RDES3_RS1V | RDES3_LD)) == (RDES3_RS1V | RDES3_LD)))
    {
        if (((d1 & RDES1_IPCE) != 0U) || (((d1 & RDES1_IPHE) != 0U) && ((d1 & (RDES1_IPV4 | RDES1_IPV6)) != 0U)))
        {
            r = ETH_RXCSUM_BAD;
        }
        else if (((d1 & (RDES1_IPV4 | RDES1_IPV6 | RDES1_IPCB | RDES1_IPHE)) == RDES1_IPV4) &&
                 ((pt == RDES1_PT_UDP) || (pt == RDES1_PT_TCP) || (pt == RDES1_PT_ICMP)))
        {
            r = ETH_RXCSUM_OK;
        }
        else
        {
            /* not checked by the engine (Table 554): the software checks */
        }
    }
    *result = r;
    return SPL_OK;
}

SPL_Status ETH_GetDmaStatus(uint32_t *flags)
{
    SPL_REQUIRE(flags != NULL, SPL_ERR_PARAM);
    *flags = ETH->DMACSR;
    return SPL_OK;
}

SPL_Status ETH_ClearDmaStatus(uint32_t mask)
{
    SPL_REQUIRE((mask & ~(ETH_DMA_IRQ_MASK | ETH_DMA_AIS | ETH_DMA_NIS)) == 0U, SPL_ERR_PARAM);
    Eth_DmaClear(mask);
    return SPL_OK;
}

SPL_Status ETH_IrqEnable(uint32_t mask)
{
    SPL_REQUIRE((mask & ~ETH_DMACIER_SRC_MASK) == 0U, SPL_ERR_PARAM);
    ETH->DMACIER = ETH->DMACIER | mask | ETH_DMACIER_SUMMARY;
    return SPL_OK;
}

SPL_Status ETH_IrqDisable(uint32_t mask)
{
    uint32_t ier;

    SPL_REQUIRE((mask & ~ETH_DMACIER_SRC_MASK) == 0U, SPL_ERR_PARAM);
    ier = ETH->DMACIER & ~mask;
    if ((ier & ETH_DMACIER_SRC_MASK) == 0U)
    {
        ier &= ~ETH_DMACIER_SUMMARY;
    }
    ETH->DMACIER = ier;
    return SPL_OK;
}

SPL_Status ETH_SetRxFilter(uint32_t flags)
{
    uint32_t pfr;

    SPL_REQUIRE((flags & ~ETH_FLAG_MASK) == 0U, SPL_ERR_PARAM);
    pfr = ETH->MACPFR & ~(ETH_MACPFR_PR | ETH_MACPFR_PM | ETH_MACPFR_DBF);
    if ((flags & ETH_FLAG_PROMISC) != 0U)
    {
        pfr |= ETH_MACPFR_PR;
    }
    if ((flags & ETH_FLAG_ALL_MULTICAST) != 0U)
    {
        pfr |= ETH_MACPFR_PM;
    }
    if ((flags & ETH_FLAG_NO_BROADCAST) != 0U)
    {
        pfr |= ETH_MACPFR_DBF;
    }
    ETH->MACPFR = pfr;
    return SPL_OK;
}
