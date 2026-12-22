#ifndef STM32H7_ETH_H
#define STM32H7_ETH_H
/* ETH driver, v0.12 (Docs/v0.12_ETH_CONTRACT.md): Ethernet MAC + DMA, RMII only, one queue, normal descriptors, one buffer per
 * frame. RM0433 Rev 9 chapter 58, ES0392 Rev 16 section 2.26. No static state: all driver state is in the caller's ETH_Handle.
 *
 * Caller duties (not checked by the driver unless a status says so):
 *  - Pins (GPIO AF11, very high speed, push-pull, no pull): PA1 REF_CLK, PA2 MDIO, PA7 CRS_DV, PC1 MDC, PC4 RXD0, PC5 RXD1,
 *    PG11 TX_EN, PG13 TXD0, PB13 TXD1 (NUCLEO-H753ZI; JP6 and SB72 ON). The 50 MHz REF_CLK comes from the PHY: without it
 *    the MAC software reset never ends (ETH_Init answers SPL_ERR_TIMEOUT).
 *  - Clock order: SYSCFG clock on -> ETH_SelectRmii() -> RCC_PERIPH_ETH1MAC, ETH1TX, ETH1RX clocks on -> ETH_Init.
 *  - Memory: descriptor rings, Rx buffers and Tx buffers must be reachable by the ETH DMA (AXI SRAM or SRAM1..3, NOT DTCM /
 *    ITCM) and cache coherent (MPU non-cacheable region or D-cache off). The driver does no cache maintenance, only __DSB().
 *  - PHY (reset, auto-negotiation, link, speed, duplex) and the ETH_IRQn handler are the caller's; the driver carries MDIO.
 *  - The Tx buffer given to ETH_TxSubmit belongs to the caller again only after ETH_TxReclaim returned it; a buffer returned
 *    by ETH_RxPoll belongs to the application until ETH_RxRelease.
 *
 * Classes (METHOD 1.12): PARAM and STATE answers on software bits are SPL_REQUIRE (FULL only); answers that report hardware
 * state (MDIO busy, descriptor ownership, DMA / frame error bits) and SPL_ERR_TIMEOUT are plain returns at every level.
 * Errata (ES0392 2.26): the driver never uses OSP, never reads MACISR, flushes the Tx queue only with the Tx DMA stopped;
 * after a fatal bus error (ETH_DMA_FBE) the only recovery is ETH_Stop (if running) + RCC reset / ETH_Init again. */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* DMA descriptor: 4 words, DSL = 0 (16 bytes). Rings must be 4-byte aligned. */
typedef struct
{
    volatile uint32_t d0;
    volatile uint32_t d1;
    volatile uint32_t d2;
    volatile uint32_t d3;
} ETH_Desc;

/* ETH_Config.flags and ETH_SetRxFilter flags (MACPFR). Default (0): unicast to MAC address 0 + broadcast + hash-less
 * multicast rejected. */
#define ETH_FLAG_PROMISC 0x1U       /* PR: pass every frame */
#define ETH_FLAG_ALL_MULTICAST 0x2U /* PM: pass every multicast frame */
#define ETH_FLAG_NO_BROADCAST 0x4U  /* DBF: reject broadcast frames */
#define ETH_FLAG_MASK 0x7U

/* ETH_Config.offload (RM0433 58.5.5 checksum offload engine). Default (0): every checksum is the software's.
 * ETH_OFFLOAD_TX_CSUM: every queued frame has TDES3.CIC = 11: the MAC computes and inserts the IPv4 header checksum and the
 * TCP / UDP / ICMP checksum including the pseudo-header (the checksum field contents are ignored; ICMP over IPv4: the field
 * must be 0x0000, RM Note). Non-IP frames (ARP) pass unchanged. Preconditions held by this driver: Tx store-and-forward
 * (MTLTQOMR.TSF) and frames <= ETH_FRAME_MAX = 1514 B, below TxQSize - (PBL + 7) x 4 = 2048 - 156 = 1892 B (RM 58.5.5).
 * A checksum engine error is reported in the TDES3 write-back (IHE bit 0, PCE bit 12, both in ES): ETH_TxReclaim answers
 * SPL_ERR_HW for that frame.
 * ETH_OFFLOAD_RX_CSUM (AIDP FINAL-001): MACCR.IPC = 1, the receive checksum offload engine checks the IPv4 header checksum and
 * the TCP / UDP / ICMP checksum of IPv4 frames (RM 58.5.5 Table 554); MTLRQOMR.DIS_TCP_EF = 1, so a frame whose only error is
 * a checksum error is NOT dropped by the MTL but delivered with its status (otherwise it vanishes uncounted). The result of
 * a held frame is read with ETH_RxGetCsum; the engine verdict never drops a frame by itself (the caller decides). */
#define ETH_OFFLOAD_TX_CSUM 0x1U
#define ETH_OFFLOAD_RX_CSUM 0x2U
#define ETH_OFFLOAD_MASK 0x3U

/* ETH_RxGetCsum results (RDES1 write-back of the held frame, RM0433 Table 584). */
#define ETH_RXCSUM_NONE 0U /* not checked: offload off, no RDES1 status, not IPv4 (ARP, IPv6), fragment, protocol other than
                            * TCP / UDP / ICMP, engine bypassed (IPCB): the software must check */
#define ETH_RXCSUM_OK 1U   /* IPv4 header checksum and TCP / UDP / ICMP checksum (and payload length) checked and correct */
#define ETH_RXCSUM_BAD 2U  /* IPHE (IPv4 / IPv6 header) or IPCE (payload checksum or length) set */

/* Frame size limits of the driver (no VLAN, no jumbo). */
#define ETH_FRAME_MAX 1514U      /* destination + source + type + payload, without CRC */
#define ETH_RING_MIN 4U
#define ETH_RING_MAX 1024U
#define ETH_RXBUF_MIN 64U
#define ETH_RXBUF_MAX 16380U

/* ETH_GetDmaStatus / ETH_ClearDmaStatus / ETH_IrqEnable masks (DMACSR bits). */
#define ETH_DMA_TI 0x00000001U  /* a frame was sent (descriptor IOC) */
#define ETH_DMA_TPS 0x00000002U /* Tx process stopped */
#define ETH_DMA_TBU 0x00000004U /* Tx buffer unavailable (ring empty) */
#define ETH_DMA_RI 0x00000040U  /* a frame was received */
#define ETH_DMA_RBU 0x00000080U /* Rx buffer unavailable (ring full: frames are lost) */
#define ETH_DMA_RPS 0x00000100U /* Rx process stopped */
#define ETH_DMA_RWT 0x00000200U /* Rx watchdog timeout */
#define ETH_DMA_ETI 0x00000400U /* early Tx interrupt */
#define ETH_DMA_ERI 0x00000800U /* early Rx interrupt */
#define ETH_DMA_FBE 0x00001000U /* fatal bus error (recovery: ETH_Init again) */
#define ETH_DMA_CDE 0x00002000U /* context descriptor error */
#define ETH_DMA_AIS 0x00004000U /* abnormal summary (sticky, w1c; cleared by ETH_ClearDmaStatus)   \
                                 */
#define ETH_DMA_NIS 0x00008000U /* normal summary (sticky, w1c; cleared by ETH_ClearDmaStatus) */
#define ETH_DMA_IRQ_MASK                                                                                                    \
    (ETH_DMA_TI | ETH_DMA_TPS | ETH_DMA_TBU | ETH_DMA_RI | ETH_DMA_RBU | ETH_DMA_RPS | ETH_DMA_RWT | ETH_DMA_ETI |         \
     ETH_DMA_ERI | ETH_DMA_FBE | ETH_DMA_CDE)

typedef struct
{
    uint8_t mac[6];       /* MAC address 0: unicast (bit 0 of mac[0] = 0), not all zero */
    uint8_t reserved[2];  /* padding to a 32-bit boundary (-Wpadded clean); ignored */
    uint32_t hclk_hz;     /* eth_hclk (AHB clock) in Hz, 20 MHz .. 300 MHz: selects the MDC divider (MDC <= 2.5 MHz) */
    uint32_t poll_budget; /* iterations for the software reset, MDIO and ETH_Stop waits; > 0 */
    ETH_Desc *tx_ring;    /* tx_count descriptors */
    uint32_t tx_count;    /* ETH_RING_MIN .. ETH_RING_MAX; at most tx_count - 1 frames are in flight */
    const uint8_t **tx_cookie; /* tx_count entries: the driver stores the ETH_TxSubmit buffer pointers here */
    ETH_Desc *rx_ring;    /* rx_count descriptors */
    uint32_t rx_count;    /* ETH_RING_MIN .. ETH_RING_MAX; at most rx_count - 1 descriptors are usable by the DMA */
    uint8_t *rx_buf;      /* rx_count buffers of rx_buf_size bytes, back to back (4-byte aligned) */
    uint32_t rx_buf_size; /* multiple of 4, ETH_RXBUF_MIN .. ETH_RXBUF_MAX, at least 1536 for full frames */
    uint32_t flags;       /* ETH_FLAG_* */
    uint32_t offload;     /* ETH_OFFLOAD_* (0: none) */
} ETH_Config;

/* Driver state (private fields), caller-owned. Zero it before the first ETH_Init. */
typedef struct
{
    uint32_t magic;
    uint32_t rings_stale; /* 1: ETH_Stop timed out with a DMA process still running; rings untouched, ETH_Start refused until ETH_Init */
    uint32_t running;
    uint32_t poll_budget;
    ETH_Desc *tx_ring;
    const uint8_t **tx_cookie;
    uint32_t tx_count;
    uint32_t tx_head; /* next descriptor to fill */
    uint32_t tx_tail; /* oldest descriptor in flight */
    uint32_t tx_used;
    ETH_Desc *rx_ring;
    uint32_t rx_count;
    uint8_t *rx_buf;
    uint32_t rx_buf_size;
    uint32_t rx_next;   /* next descriptor to poll */
    uint32_t rx_held;   /* 1 while a polled frame has not been released */
    uint32_t tx_cic;    /* TDES3.CIC bits ORed into every queued frame (ETH_OFFLOAD_TX_CSUM) */
    uint32_t rx_ipc;    /* 1: MACCR.IPC set by ETH_Init (ETH_OFFLOAD_RX_CSUM) */
} ETH_Handle;

    /* STATE: SYSCFG clock off, or any of ETH1MAC / ETH1TX / ETH1RX clocks on (EPIS may change only with them off). */
    SPL_Status ETH_SelectRmii(void);
    /* Software reset, MTL / MAC / DMA setup. The MAC transmitter / receiver and the DMA are NOT started (ETH_Start).
     * PARAM: see ETH_Config. STATE: an ETH clock off, EPIS != RMII, or MAC / DMA already running. SPL_ERR_TIMEOUT: reset did
     * not end within poll_budget (no PHY clock?): the peripheral is partly reset, retry after RCC reset. PARAM also: a bit
     * outside ETH_OFFLOAD_MASK in cfg->offload; tx_ring, rx_ring, rx_buf (rx_count x rx_buf_size) and tx_cookie share a
     * byte (blocks may touch; M460-008 propagation). ETH_OFFLOAD_RX_CSUM sets MACCR.IPC and MTLRQOMR.DIS_TCP_EF (both cleared
     * otherwise). */
    SPL_Status ETH_Init(ETH_Handle *h, const ETH_Config *cfg);
    /* Starts the DMA (Rx, Tx), then the MAC (TE, RE). First clears TPS / RPS left by ETH_Stop and
     * the AIS summary when no other enabled abnormal source is set (Q-020 4a, as
     * ETH_ClearDmaStatus). STATE: not initialised or already running. */
    SPL_Status ETH_Start(ETH_Handle *h);
    /* RM 58.9.5 stop order: Tx DMA, wait idle, MAC, Rx drain, Rx DMA, flush Tx queue. STATE: not running; a frame of
     * ETH_RxPoll is still held (every level, nothing written: the ring reset would give its buffer back to the DMA while it
     * is read; ETH_RxRelease first).
     * SPL_ERR_TIMEOUT: an idle wait exceeded poll_budget (MAC and DMA are asked to stop anyway, the Tx flush is skipped; no
     * further wait is spent after the first timeout, the Rx DMA stop is waited for only with the Tx DMA stopped / suspended:
     * a call blocks for at most one poll_budget plus the final Rx DMA wait of a stopped Tx DMA). When both
     * DMA processes are stopped the rings are reset: queued Tx frames and Rx frames not yet polled are dropped, Tx buffers are
     * not returned. When a DMA process is still not stopped the rings are NOT touched (no write to a running DMA);
     * ETH_Start then answers STATE until ETH_Init (software reset) ran again. The handle stays valid, so MDIO (PHY access) keeps
     * working and the PHY link can still be read. */
    SPL_Status ETH_Stop(ETH_Handle *h);
    /* Forced stop for recovery (fatal bus error ETH_DMA_FBE, an ETH_Stop timeout): clears TE, RE, ST, SR without waiting and
     * invalidates the handle; then RCC reset / ETH_Init (software reset) again. STATE: handle not initialised. */
    SPL_Status ETH_Abort(ETH_Handle *h);
    /* MACCR.FES / DM; 10 Mbit/s also sets MTLRQOMR.FEP (errata 2.26.20), 100 clears it. PARAM: speed not 10 or 100, full_duplex > 1. STATE: not initialised, or MAC / DMA running (stop first). BUSY: full -> half duplex change while MTLTQDR / MACDR are not zero (errata 2.26.10 FTQ precondition); nothing was written, retry later. */
    SPL_Status ETH_SetLink(const ETH_Handle *h, uint32_t speed_mbps, uint32_t full_duplex);
    /* Clause 22 MDIO. PARAM: phy > 31, reg > 31, NULL. SPL_BUSY: an MDIO operation is still running at the call. SPL_ERR_TIMEOUT:
     * the operation did not end within poll_budget. */
    SPL_Status ETH_MdioRead(const ETH_Handle *h, uint32_t phy, uint32_t reg, uint16_t *val);
    SPL_Status ETH_MdioWrite(const ETH_Handle *h, uint32_t phy, uint32_t reg, uint16_t val);
    /* Queues one frame (len 1 .. ETH_FRAME_MAX, no copy; with ETH_OFFLOAD_TX_CSUM the MAC inserts the checksums). STATE: not
     * running. SPL_WOULD_BLOCK: no free descriptor. */
    SPL_Status ETH_TxSubmit(ETH_Handle *h, const uint8_t *buf, uint32_t len);
    /* Returns the oldest finished Tx buffer. SPL_WOULD_BLOCK: none finished. SPL_ERR_HW: finished with an error (*status =
     * TDES3 write-back word; the buffer is returned and the descriptor freed anyway). *status may be set on SPL_OK too. */
    SPL_Status ETH_TxReclaim(ETH_Handle *h, const uint8_t **buf, uint32_t *status);
    /* Next received frame (no copy; *len without CRC). STATE: not running or a previous frame is still held (ETH_RxRelease).
     * SPL_WOULD_BLOCK: no frame. SPL_ERR_HW: error frame (CRC, giant, overflow, watchdog, receive error) or a frame split over
     * several buffers: *status = RDES3, *buf / *len are set; ETH_RxRelease is required in every case except WOULD_BLOCK. */
    SPL_Status ETH_RxPoll(ETH_Handle *h, uint8_t **buf, uint32_t *len, uint32_t *status);
    /* Gives the held descriptor back to the DMA. STATE: nothing held. */
    SPL_Status ETH_RxRelease(ETH_Handle *h);
    /* *result = ETH_RXCSUM_NONE / OK / BAD for the frame held since the last ETH_RxPoll (OK or ERR_HW), from its RDES1
     * write-back: NONE unless the handle has ETH_OFFLOAD_RX_CSUM and RDES3.RS1V and LD are set; BAD when IPCE is set, or IPHE
     * with IPV4 or IPV6 (IPHE is valid only then); OK when IPV4 is set, IPV6, IPCB, IPHE and IPCE are clear and the payload
     * type is UDP, TCP or ICMP; NONE otherwise. Reads the descriptor only. PARAM: NULL. STATE: not initialised, nothing held. */
    SPL_Status ETH_RxGetCsum(const ETH_Handle *h, uint32_t *result);
    SPL_Status ETH_GetDmaStatus(uint32_t *flags);
    /* Writes mask to DMACSR (write 1 to clear), reads it back, then clears the sticky NIS / AIS
     * summary of a group (normal TI / TBU / RI / ERI, abnormal TPS / RBU / RPS / RWT / ETI / FBE /
     * CDE) that has no source left set among the ones enabled in DMACIER (RM0433 58.11.2: the
     * software clears the summary each time it clears a source; Q-020 4a). A source that sets
     * between the read and the summary write keeps its own bit: poll with ETH_GetDmaStatus. PARAM:
     * mask has a bit outside ETH_DMA_IRQ_MASK | ETH_DMA_AIS | ETH_DMA_NIS. */
    SPL_Status ETH_ClearDmaStatus(uint32_t mask);
    /* DMACIER: normal / abnormal summary enables are kept set while any source bit is enabled. PARAM: bit outside
     * ETH_DMA_IRQ_MASK. */
    SPL_Status ETH_IrqEnable(uint32_t mask);
    SPL_Status ETH_IrqDisable(uint32_t mask);
    /* MACPFR. PARAM: bit outside ETH_FLAG_MASK. */
    SPL_Status ETH_SetRxFilter(uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_ETH_H */
