#ifndef STM32F4XX_ETH_H
#define STM32F4XX_ETH_H
/* Autometry ETH driver for STM32F405/407/415/417 (STM32F40_41xxx): Ethernet MAC + DMA, RMII only, one Tx and one Rx ring,
 * enhanced 32-byte descriptors in ring mode (EDFE = 1, F-18), one frame = one descriptor = one buffer. RM0090 Rev 22 chapter 33, ES0182 Rev 19
 * section 2.16. Written from scratch (decision D-11): the ST STM32F4x7 ETH Driver V1.1.0 was used as a register reference only.
 * Contract: Docs/ETH_CONTRACT.md (F-nn hardware facts, E-nn API rows, D-n decisions). API names and signatures follow the eSPL
 * H7 ETH driver (D-2), so the LAN port (eSPL/LAN/port/stm32f4) has the same shape.
 *
 * Rules for every API (contract "Ortak kurallar"):
 *  - Return SPL_Status (eSPL/Common/Inc/spl_status.h; add that directory to the include path). Order of answers: PARAM ->
 *    STATE -> BUSY / WOULD_BLOCK -> HW -> TIMEOUT. A failing call writes nothing, except SPL_ERR_TIMEOUT (the API comment says
 *    what was written).
 *  - Every argument and state check is a plain if, active in every build (no check level, no assert_param; D-2).
 *  - No static driver state: all state is in the caller's ETH_Handle (D-3). One instance (ETH).
 *  - Waits exist only for the software reset, MDIO, ETH_Stop and the Tx FIFO flush; each is bounded by cfg->poll_budget
 *    iterations (D-7). ERRATA ES0182 2.16.6: the driver keeps a fixed delay of at least 2 us (derived from cfg->hclk_hz) before
 *    a write that may follow an earlier write to the same MAC / DMA register (D-10).
 *  - Store-and-forward in both directions is fixed (DMAOMR TSF = RSF = 1; ERRATA ES0182 2.16.4 / 2.16.5 / 2.16.10; D-8).
 *    Checksum offload is optional (ETH_Config.offload, D-5 revised 2026-12-01); no PTP, PMT, MMC, VLAN, flow control or jumbo
 *    frames (D-5). The MAC adds the CRC and pads short frames.
 *
 * Caller (not checked by the driver unless a status says so):
 *  - Pins, AF11, very high speed, push-pull, no pull: PA1 REF_CLK, PA2 MDIO, PA7 CRS_DV, PC1 MDC, PC4 RXD0, PC5 RXD1, TX_EN
 *    PB11 or PG11, TXD0 PB12 or PG13, TXD1 PB13 or PG14 (board schematic). GPIO clocks on.
 *  - Clock and reset order (F-01): RCC_APB2ENR.SYSCFGEN = 1 -> RCC_AHB1RSTR.ETHMACRST = 1 with the ETHMAC / ETHMACTX /
 *    ETHMACRX clocks off -> ETH_SelectRmii() -> ETHMACRST = 0 -> ETHMACEN, ETHMACTXEN, ETHMACRXEN on -> ETH_Init. The PHY's
 *    50 MHz REF_CLK must reach PA1: without it the software reset never ends (ETH_Init answers SPL_ERR_TIMEOUT; F-03).
 *  - Memory: rings, Rx buffers and Tx buffers in SRAM1 / SRAM2 (0x2000_0000 ..), 4-byte aligned. CCM RAM (0x1000_0000) is not
 *    reachable by the ETH DMA (fatal bus error ETH_DMA_FBE). The F4 has no data cache; the driver orders its descriptor writes
 *    with __DMB() / __DSB().
 *  - NVIC (ETH_IRQn) and the handler are the caller's; polling without interrupts (lwIP NO_SYS) works.
 *  - PHY reset, auto-negotiation, link, speed and duplex are the application's; it reads them over MDIO and calls
 *    ETH_SetLink before ETH_Start. The driver carries MDIO only (D-9). After ETH_Init the MAC is at its reset speed
 *    (10 Mbit/s, half duplex) until ETH_SetLink is called.
 *  - cfg->hclk_hz must be the real HCLK: it selects the MDC divider (F-08) and sizes the ES0182 2.16.6 delay.
 *  - Calls on one handle are not reentrant: one context (main loop or one ISR level) owns the handle.
 *
 * Usage: ETH_SelectRmii, ETH_Init, (PHY over MDIO), ETH_SetLink, ETH_Start, then ETH_TxSubmit / ETH_TxReclaim /
 * ETH_RxPoll / ETH_RxRelease; ETH_Stop (link lost) -> ETH_SetLink -> ETH_Start. Recovery after ETH_DMA_FBE, a stopped
 * process or an ETH_Stop / ETH_Init timeout: ETH_Abort, then ETH_Init (software reset); the driver does not recover by itself. */
#include <stdint.h>
#include "stm32f4xx.h"
#include "spl_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* DMA descriptor, enhanced format (32 bytes, DMABMR.EDFE = 1, DSL = 0; RM 33.6.7 / 33.6.8). Words 0..3 have the normal
 * descriptor meaning; RDES4 carries the extended receive status (checksum engine), TDES4..7 / RDES5..7 are reserved or PTP
 * time stamps (PTP not used, D-5). F-18: RM0090 requires this format with IPCO = 1; the normal format reports a payload the
 * engine bypassed (fragment, unknown protocol) as checked (board, HW-F4E-11). One format for every configuration keeps the
 * ring layout independent of ETH_Config.offload. Ring mode: TER / RER mark the last descriptor, the second address word is
 * not used as a chain pointer. Rings must be 4-byte aligned. */
typedef struct
{
    volatile uint32_t d0;
    volatile uint32_t d1;
    volatile uint32_t d2;
    volatile uint32_t d3;
    volatile uint32_t d4; /* RDES4: extended status (valid when RDES0.ESA = 1); TDES4: reserved, written 0 */
    volatile uint32_t d5; /* reserved, written 0 */
    volatile uint32_t d6; /* PTP time stamp low (not used), written 0 */
    volatile uint32_t d7; /* PTP time stamp high (not used), written 0 */
} ETH_Desc;

/* ETH_Config.flags and ETH_SetRxFilter flags (MACFFR). Default (0): unicast to MAC address 0, every broadcast, multicast
 * rejected (perfect filter, no hash). */
#define ETH_FLAG_PROMISC 0x1U       /* MACFFR.PM: pass every frame */
#define ETH_FLAG_ALL_MULTICAST 0x2U /* MACFFR.PAM: pass every multicast frame */
#define ETH_FLAG_NO_BROADCAST 0x4U  /* MACFFR.BFD: reject broadcast frames */
#define ETH_FLAG_MASK 0x7U

/* ETH_Config.offload (RM0090 33.5.6 "Transmit / Receive checksum offload", D-5 revised 2026-12-01). Default (0): every checksum
 * is the software's.
 * ETH_OFFLOAD_TX_CSUM: every queued frame has TDES0.CIC = 11: the MAC computes and inserts the IPv4 header checksum and the
 * TCP / UDP / ICMP checksum including the pseudo-header (the checksum field is ignored; ICMP over IPv4: the field must be
 * 0x0000, RM note). Non-IP frames (ARP) pass unchanged. Preconditions held by this driver: Tx store-and-forward (DMAOMR.TSF,
 * fixed) and frames <= ETH_FRAME_MAX = 1514 B, below the 2 KB Tx FIFO (RM: a frame larger than the FIFO gets the IPv4 header
 * checksum only). A checksum engine error (TDES0 IHE bit 16, IPE bit 12) is part of TDES0.ES: ETH_TxReclaim answers
 * SPL_ERR_HW for that frame. ERRATA ES0182 2.16.4 (wrong L3 checksum in IPv6 frames without TCP / UDP / ICMP payload) does
 * not apply to an IPv4-only stack; an IPv6 sender must not use this flag.
 * ETH_OFFLOAD_RX_CSUM: MACCR.IPCO = 1, the receive engine checks the IPv4 header checksum and the TCP / UDP / ICMP checksum and
 * reports it in RDES4 (IPV4PR, IPV6PR, IPCB, IPPE, IPHE, IPPT; valid with RDES0.ESA = 1, RM 33.6.8 enhanced descriptors,
 * F-18); DMAOMR.DTCEFD = 1, so a frame whose only error is a checksum error is NOT dropped by the MAC but delivered with its
 * status (otherwise it vanishes uncounted). The MAC sets RDES0.ES for such a frame (board, F-18; not in the RM ES list):
 * ETH_RxPoll answers SPL_OK for it (no CRC / receive / watchdog / collision / overflow / descriptor error, RDES4 IPPE or
 * IPHE set) and ETH_RxGetCsum answers BAD. The result of a held frame is read with ETH_RxGetCsum; the engine verdict never
 * drops a frame by itself (the caller decides). With EDFE = 1, RDES0 bit 7 is TSV, not the giant frame flag: ETH_RxPoll
 * refuses an over-long frame by its FL range check (F-15).
 * ERRATA ES0182 2.16.9 (control frames reported as checked IPv4 without extended status): MACFFR.PCF = 00 drops control
 * frames, the extended status is used, and ETH_RxGetCsum answers OK only for type 0x0800. ES0182 2.16.10 (wrong status in
 * cut-through): RSF = 1 is fixed. */
#define ETH_OFFLOAD_TX_CSUM 0x1U
#define ETH_OFFLOAD_RX_CSUM 0x2U
#define ETH_OFFLOAD_MASK 0x3U

/* ETH_RxGetCsum results */
#define ETH_RXCSUM_NONE 0U /* not checked: offload off, error frame, no extended status, not IPv4 (ARP, IPv6, 802.3), fragment,
                            * protocol other than TCP / UDP / ICMP (engine bypassed, IPCB): the software must check */
#define ETH_RXCSUM_OK 1U   /* IPv4 frame, header checksum and TCP / UDP / ICMP checksum (and payload length) checked and correct */
#define ETH_RXCSUM_BAD 2U  /* RDES4 IPPE (payload checksum or length), or IPHE with IPV4PR / IPV6PR (header) */

/* Frame and ring limits of the driver (no VLAN insertion, no jumbo frames). */
#define ETH_FRAME_MIN 14U        /* ETH_TxSubmit: destination + source + type */
#define ETH_FRAME_MAX 1514U      /* destination + source + type + payload, without CRC */
#define ETH_RX_FL_MIN 64U        /* RDES0.FL range accepted by ETH_RxPoll (with CRC; F-15) */
#define ETH_RX_FL_MAX 1522U
#define ETH_RING_MIN 2U
#define ETH_RING_MAX 1024U
#define ETH_RXBUF_MIN 1524U      /* a whole frame (1522 with CRC) fits one buffer: no split frames */
#define ETH_RXBUF_MAX 8188U      /* RDES1.RBS1 is 13 bits; multiple of 4 */
#define ETH_HCLK_MIN 20000000UL  /* MDC divider table (F-08) */
#define ETH_HCLK_MAX 180000000UL

/* ETH_GetDmaStatus / ETH_ClearDmaStatus / ETH_IrqEnable / ETH_IrqDisable masks (DMASR / DMAIER bits, RM 33.8.2). */
#define ETH_DMA_TI 0x00000001U  /* TS: a frame was sent (TDES0.IC) */
#define ETH_DMA_TPS 0x00000002U /* TPSS: Tx process stopped */
#define ETH_DMA_TBU 0x00000004U /* TBUS: Tx buffer unavailable (ring empty, Tx DMA suspended) */
#define ETH_DMA_TJT 0x00000008U /* TJTS: Tx jabber timeout */
#define ETH_DMA_RO 0x00000010U  /* ROS: Rx FIFO overflow */
#define ETH_DMA_TU 0x00000020U  /* TUS: Tx underflow */
#define ETH_DMA_RI 0x00000040U  /* RS: a frame was received */
#define ETH_DMA_RBU 0x00000080U /* RBUS: Rx buffer unavailable (ring full: frames are lost) */
#define ETH_DMA_RPS 0x00000100U /* RPSS: Rx process stopped */
#define ETH_DMA_RWT 0x00000200U /* RWTS: Rx watchdog timeout */
#define ETH_DMA_ETI 0x00000400U /* ETS: early Tx interrupt */
#define ETH_DMA_FBE 0x00002000U /* FBES: fatal bus error (recovery: ETH_Abort + ETH_Init) */
#define ETH_DMA_ERI 0x00004000U /* ERS: early Rx interrupt */
#define ETH_DMA_AIS 0x00008000U /* abnormal interrupt summary (status only, sticky: clear it with its sources) */
#define ETH_DMA_NIS 0x00010000U /* normal interrupt summary (status only, sticky: clear it with its sources) */
#define ETH_DMA_IRQ_MASK                                                                                                    \
    (ETH_DMA_TI | ETH_DMA_TPS | ETH_DMA_TBU | ETH_DMA_TJT | ETH_DMA_RO | ETH_DMA_TU | ETH_DMA_RI | ETH_DMA_RBU |           \
     ETH_DMA_RPS | ETH_DMA_RWT | ETH_DMA_ETI | ETH_DMA_FBE | ETH_DMA_ERI)
/* Read-only fields of the ETH_GetDmaStatus word (CMSIS names): ETH_DMASR_TPS (22:20), ETH_DMASR_RPS (19:17),
 * ETH_DMASR_EBS (25:23). */

/* TDES0 of a reclaimed Tx descriptor (ETH_TxReclaim *status) and RDES0 of a polled Rx descriptor (ETH_RxPoll *status):
 * RM 33.6.7 / 33.6.8 bit names. */
#define ETH_TDES0_ES 0x00008000U /* error summary */
#define ETH_TDES0_UF 0x00000002U /* underflow */
#define ETH_RDES0_FL_POS 16U     /* frame length 29:16, with CRC */
#define ETH_RDES0_FL_MASK 0x3FFF0000U
#define ETH_RDES0_ES 0x00008000U /* error summary */
#define ETH_RDES0_DE 0x00004000U /* descriptor error: frame truncated, the DMA owned no next descriptor (F-06) */
#define ETH_RDES0_FS 0x00000200U
#define ETH_RDES0_LS 0x00000100U
#define ETH_RDES0_CE 0x00000002U /* CRC error */

typedef struct
{
    uint8_t mac[6];        /* MAC address 0: unicast (bit 0 of mac[0] = 0), not all zero; mac[0] is the first byte on the wire */
    uint8_t reserved[2];   /* padding to a 32-bit boundary; ignored */
    uint32_t hclk_hz;      /* HCLK in Hz, ETH_HCLK_MIN .. ETH_HCLK_MAX: MDC divider (F-08) and the ES0182 2.16.6 delay */
    uint32_t poll_budget;  /* iterations for the software reset, MDIO, ETH_Stop and Tx FIFO flush waits; > 0 */
    ETH_Desc *tx_ring;     /* tx_count descriptors, 4-byte aligned, SRAM1 / SRAM2 */
    uint32_t tx_count;     /* ETH_RING_MIN .. ETH_RING_MAX; up to tx_count frames in flight */
    ETH_Desc *rx_ring;     /* rx_count descriptors, 4-byte aligned, SRAM1 / SRAM2 */
    uint32_t rx_count;     /* ETH_RING_MIN .. ETH_RING_MAX */
    uint8_t *rx_buf;       /* rx_count buffers of rx_buf_size bytes, back to back, 4-byte aligned, SRAM1 / SRAM2; ignored
                            * (may be NULL) when rx_bufs is set */
    uint32_t rx_buf_size;  /* multiple of 4, ETH_RXBUF_MIN .. ETH_RXBUF_MAX (whole frame + CRC in one buffer) */
    uint32_t flags;        /* ETH_FLAG_* */
    uint32_t offload;      /* ETH_OFFLOAD_* (0: none) */
    uint8_t **rx_bufs;     /* NULL: Rx buffers from rx_buf. Otherwise a table of rx_count buffer pointers in the caller's
                            * memory (D-12): entry i is descriptor i's buffer (rx_buf_size bytes, 4-byte aligned, SRAM1 /
                            * SRAM2). The driver reads it at every ring reset (ETH_Init, ETH_Stop) and at ETH_RxRelease, and
                            * writes it only in ETH_RxSwap. The caller fills it once before the first ETH_Init and keeps it
                            * (no clear, no refill) across ETH_Abort / ETH_Init: a swapped-out buffer is not in it. */
} ETH_Config;

/* Driver state in the caller's memory (D-3). Fields are private; the LAN port reads running, rx_held, rx_bufs, tx_head,
 * tx_count, tx_used, tx_cic and rx_buf_size.
 * Zero it before the first ETH_Init. */
typedef struct
{
    uint32_t magic;       /* valid after ETH_Init; cleared by ETH_Abort and at the start of ETH_Init */
    uint32_t rings_stale; /* 1: ETH_Stop timed out, rings untouched; ETH_Start refused until ETH_Init */
    uint32_t running;     /* 1 between ETH_Start and ETH_Stop / ETH_Abort */
    uint32_t poll_budget;
    uint32_t f12_loops;   /* ES0182 2.16.6 delay: loop iterations for >= 2 us at hclk_hz */
    uint32_t mdc_cr;      /* MACMIIAR.CR field value (already shifted) */
    ETH_Desc *tx_ring;
    uint32_t tx_count;
    uint32_t tx_head;     /* next descriptor to fill */
    uint32_t tx_tail;     /* oldest descriptor in flight */
    uint32_t tx_used;     /* descriptors submitted and not yet reclaimed */
    ETH_Desc *rx_ring;
    uint32_t rx_count;
    uint8_t *rx_buf;
    uint32_t rx_buf_size;
    uint8_t **rx_bufs;    /* ETH_Config.rx_bufs (NULL: rx_buf) */
    uint8_t *rx_cur;      /* buffer of the held frame (the pointer ETH_RxPoll returned) */
    uint32_t rx_next;     /* next descriptor to poll */
    uint32_t rx_held;     /* 1 while a polled frame has not been released */
    uint32_t rx_swapped;  /* 1: ETH_RxSwap already replaced the held frame's buffer */
    uint32_t maccr_base;  /* MACCR without TE / RE / FES / DM (IPCO with ETH_OFFLOAD_RX_CSUM) */
    uint32_t dmaomr_base; /* DMAOMR without ST / SR / FTF (DTCEFD with ETH_OFFLOAD_RX_CSUM) */
    uint32_t tx_cic;      /* TDES0.CIC bits ORed into every queued frame (ETH_OFFLOAD_TX_CSUM) */
    uint32_t rx_ipc;      /* 1: MACCR.IPCO set by ETH_Init (ETH_OFFLOAD_RX_CSUM) */
} ETH_Handle;

    /* E01. Selects RMII: SYSCFG_PMC.MII_RMII_SEL = 1 (read-modify-write of bit 23 only; F-01). STATE: SYSCFG clock off,
     * ETHMACRST = 0 (MAC not held in reset) or any of the ETHMAC / ETHMACTX / ETHMACRX clocks on.
     * Caller: the reset / clock order in the file header. */
    SPL_Status ETH_SelectRmii(void);

    /* E02. Software reset (DMABMR.SR, wait), then in RM 33.6.1 order (F-02): DMABMR, DMAIER = 0, rings (Rx OWN last) and
     * DMARDLAR / DMATDLAR, MACA0HR / MACA0LR, MACFFR, MACCR, DMAOMR last; each register once. The MAC transmitter / receiver
     * and the DMA are NOT started (TE, RE, ST, SR stay 0; ETH_Start, D-6). MACCR: 10 Mbit/s half duplex, IPCO = 1 only with
     * ETH_OFFLOAD_RX_CSUM, no pad / CRC strip (APCS = 0, CSTF = 0). DMAOMR: TSF = RSF = OSF = 1, FEF = 0, DTCEFD = 1 only with
     * ETH_OFFLOAD_RX_CSUM. ETH_OFFLOAD_TX_CSUM sets TDES0.CIC = 11 in every ETH_TxSubmit (no register).
     * PARAM: h or cfg NULL, MAC multicast or zero, hclk_hz outside ETH_HCLK_MIN .. ETH_HCLK_MAX, poll_budget 0, a ring or
     * buffer NULL or not 4-byte aligned, a count outside ETH_RING_MIN .. ETH_RING_MAX, rx_buf_size outside
     * ETH_RXBUF_MIN .. ETH_RXBUF_MAX or not a multiple of 4, unknown flags, a bit outside ETH_OFFLOAD_MASK in offload. STATE: ETHMAC / ETHMACTX / ETHMACRX clock off,
     * ETHMACRST = 1, MII_RMII_SEL = 0, or MACCR.TE / RE or DMAOMR.ST / SR set (stop or abort first).
     * TIMEOUT: the reset did not end within poll_budget (no REF_CLK?). State on failure: DMABMR.SR was written, the handle is
     * invalid (magic cleared); nothing else was written. Recovery: check REF_CLK / the PHY, RCC reset the MAC, ETH_Init again.
     * Caller: rings and buffers stay valid and untouched by the application while the handle is in use. */
    SPL_Status ETH_Init(ETH_Handle *h, const ETH_Config *cfg);

    /* E03. Clears DMASR TUS and TBUS (F-19: a Tx underflow status left by ETH_Stop would keep the Tx DMA suspended), starts
     * the MAC (MACCR TE = RE = 1, one write), then the DMA (DMAOMR ST = SR = 1, one write) and gives an Rx poll
     * demand. ERRATA ES0182 2.16.6: a >= 2 us delay precedes each of the two writes. PARAM: h NULL. STATE: handle not
     * initialised, already running, or rings_stale (ETH_Stop timed out: ETH_Init first).
     * Caller: ETH_SetLink with the PHY's speed / duplex before the first start. */
    SPL_Status ETH_Start(ETH_Handle *h);

    /* E04. Stops in this order: (1) DMAOMR.ST = 0, (2) wait DMASR.TPS stopped (F-20: not suspended; up to one frame on the
     * wire, about 125 us at 100 Mbit/s), (3) wait MACDBGR.TFNE = 0,
     * (4) MACCR TE = RE = 0, (5) wait MACDBGR.RFFL = 00, (6) DMAOMR.SR = 0, (7) Tx FIFO flush only with TFNE = 0, wait FTF = 0,
     * (8) wait TPS and RPS stopped, then the rings and indices return to the start state: queued Tx frames and unread Rx frames
     * are dropped, Tx buffers are not returned. FES / DM are kept. PARAM: h NULL. STATE: not running.
     * TIMEOUT: a wait exceeded poll_budget. State on failure: the later register steps (4) and (6) are still written, no
     * later wait and no flush are done, the rings are NOT touched, running = 0 and rings_stale = 1 (ETH_Start answers STATE).
     * The handle stays valid, MDIO keeps working. Recovery: ETH_Abort, ETH_Init.
     * Caller: no ETH_TxSubmit / ETH_RxPoll from another context during the call. */
    SPL_Status ETH_Stop(ETH_Handle *h);

    /* E16. Forced stop for recovery (ETH_DMA_FBE, an ETH_Stop timeout): after a >= 2 us delay (ES0182 2.16.6) DMAOMR ST = SR = 0
     * (skipped while a Tx FIFO flush is still running: ST / SR were already cleared by ETH_Stop) and MACCR TE = RE = 0, without
     * waiting; the handle becomes invalid. PARAM: h NULL. STATE: handle not initialised.
     * Caller: ETH_Init (software reset) before any further use of the handle. */
    SPL_Status ETH_Abort(ETH_Handle *h);

    /* E05. MACCR.FES (1 = 100 Mbit/s) and MACCR.DM (1 = full duplex), one write after a >= 2 us delay (ES0182 2.16.6).
     * PARAM: h NULL, speed_mbps not 10 or 100, full_duplex > 1. STATE: handle not initialised, running, or any of MACCR.TE /
     * RE, DMAOMR.ST / SR set. Caller: the values read from the PHY after auto-negotiation. */
    SPL_Status ETH_SetLink(const ETH_Handle *h, uint32_t speed_mbps, uint32_t full_duplex);

    /* E06 / E07. Clause 22 MDIO through MACMIIAR / MACMIIDR. PARAM: h NULL, val NULL (read), phy > 31, reg > 31.
     * STATE: handle not initialised. BUSY: MACMIIAR.MB = 1 at the call (nothing written). TIMEOUT: MB did not clear within
     * poll_budget; on a read *val is not written. Recovery (BUSY / TIMEOUT): retry later; a PHY that never answers leaves MB
     * set until ETH_Init. Caller: none. */
    SPL_Status ETH_MdioRead(const ETH_Handle *h, uint32_t phy, uint32_t reg, uint16_t *val);
    SPL_Status ETH_MdioWrite(const ETH_Handle *h, uint32_t phy, uint32_t reg, uint16_t val);

    /* E08. Queues one frame of len bytes (ETH_FRAME_MIN .. ETH_FRAME_MAX, without CRC), no copy: TDES2 = buf, TDES1 = len,
     * TDES3 = 0, __DMB, TDES0 = OWN | IC | LS | FS (| CIC = 11 with ETH_OFFLOAD_TX_CSUM | TER on the last descriptor) in one
     * write, __DSB,
     * then a Tx poll demand on every call.
     * PARAM: h or buf NULL, len out of range. STATE: handle not initialised or not running. WOULD_BLOCK: the next descriptor is
     * owned by the DMA or not yet reclaimed (all tx_count descriptors in flight); nothing written.
     * Caller: buf stays valid and unchanged until ETH_TxReclaim returns it. */
    SPL_Status ETH_TxSubmit(ETH_Handle *h, const uint8_t *buf, uint32_t len);

    /* E18. Queues one frame held in two buffers (zero-copy of a two-part frame, e.g. lwIP header pbuf + data pbuf): ring
     * mode buffer 2 of the same descriptor (TDES3 = buf2, TDES1.TBS2 = len2; RM0090 33.6.7). Otherwise as E08 (TDES2 = buf,
     * TBS1 = len, one TDES0 write with OWN last, poll demand); ETH_TxReclaim returns buf. PARAM: h, buf or buf2 NULL, len or
     * len2 0, len + len2 outside ETH_FRAME_MIN .. ETH_FRAME_MAX. STATE / WOULD_BLOCK: as E08.
     * Caller: both buffers stay valid and unchanged until ETH_TxReclaim returns buf. */
    SPL_Status ETH_TxSubmit2(ETH_Handle *h, const uint8_t *buf, uint32_t len, const uint8_t *buf2, uint32_t len2);

    /* E09. Returns the oldest finished Tx buffer (*buf, the pointer given to ETH_TxSubmit) and its TDES0 status word (*status,
     * also on SPL_OK). PARAM: h, buf or status NULL. STATE: handle not initialised. WOULD_BLOCK: none in flight, or the oldest
     * is still owned by the DMA. HW: TDES0.ES = 1 (frame not sent correctly); the buffer is returned and the descriptor freed
     * anyway. Caller: none. */
    SPL_Status ETH_TxReclaim(ETH_Handle *h, const uint8_t **buf, uint32_t *status);

    /* E10. Next received frame, no copy: *buf = the descriptor's buffer, *len = FL - 4 (CRC not counted), *status = RDES0.
     * PARAM: an argument NULL. STATE: handle not initialised, not running, or a polled frame is still held (ETH_RxRelease).
     * WOULD_BLOCK: the next descriptor is owned by the DMA; nothing written. HW: RDES0 ES or DE set, FS and LS not both set,
     * or FL outside ETH_RX_FL_MIN .. ETH_RX_FL_MAX (F-05, F-06, F-15): *len = 0, *buf and *status are set. Exception with
     * ETH_OFFLOAD_RX_CSUM: ES set only for a checksum error (CE, RE, RWT, LCO, OE, DE clear, ESA set, RDES4 IPPE or IPHE)
     * is answered SPL_OK (F-18); ETH_RxGetCsum then answers BAD.
     * Caller: ETH_RxRelease after every SPL_OK and SPL_ERR_HW answer; the buffer is the application's until then. */
    SPL_Status ETH_RxPoll(ETH_Handle *h, uint8_t **buf, uint32_t *len, uint32_t *status);

    /* E11. Gives the held Rx descriptor back to the DMA (RDES1 / RDES2 rewritten, __DMB, RDES0 = OWN in one write, __DSB) and
     * gives an Rx poll demand on every call. PARAM: h NULL. STATE: handle not initialised or nothing held. Caller: none. */
    SPL_Status ETH_RxRelease(ETH_Handle *h);

    /* E19. Zero-copy receive (D-12): hands the held frame's buffer to the caller for good and puts buf in its place:
     * rx_bufs[descriptor] = buf; the next ETH_RxRelease gives buf to the DMA. Writes no descriptor and no register.
     * PARAM: h or buf NULL, buf not 4-byte aligned. STATE: handle not initialised, not running, no rx_bufs table, nothing held,
     * or ETH_RxSwap already done for this frame. Caller: buf is rx_buf_size bytes in SRAM1 / SRAM2, owned by nobody else (not
     * in the table, not lent); ETH_RxGetCsum still reads the swapped-out buffer until ETH_RxRelease (keep its bytes 12..13
     * until then, or ask before the swap). The swapped-out buffer may be given back later through another ETH_RxSwap. */
    SPL_Status ETH_RxSwap(ETH_Handle *h, uint8_t *buf);

    /* E20. Cheap query for a polling loop: 1 when ETH_RxPoll would find a frame (handle running, nothing held, the next Rx
     * descriptor owned by the CPU), else 0 (also for h NULL or a handle not initialised). Reads one descriptor word and the
     * handle; writes nothing. A 1 is a hint: ETH_RxPoll still decides (and checks the frame). */
    uint32_t ETH_RxReady(const ETH_Handle *h);

    /* E21. Cheap query for a polling loop: 1 when ETH_TxReclaim would return a frame (a frame in flight whose descriptor the
     * DMA has given back), else 0 (also for h NULL or a handle not initialised). Reads one descriptor word and the handle;
     * writes nothing. */
    uint32_t ETH_TxDone(const ETH_Handle *h);

    /* E17. *result = ETH_RXCSUM_NONE / OK / BAD for the frame held since the last ETH_RxPoll, from its RDES4 extended status
     * and the frame's Ethernet type: NONE unless the handle has ETH_OFFLOAD_RX_CSUM and RDES0 has FS, LS and ESA set and CE,
     * RE, RWT, LCO, OE and DE clear (ES alone may be set by a checksum error, F-18; an error frame is answered SPL_ERR_HW by
     * ETH_RxPoll anyway); BAD when IPPE is set, or IPHE with IPV4PR or
     * IPV6PR; OK when IPV4PR is set, IPV6PR, IPCB, IPHE and IPPE are clear, IPPT is UDP, TCP or ICMP and the type at bytes
     * 12..13 is 0x0800 (ES0182 2.16.9); NONE otherwise. Reads the descriptor and two buffer bytes only, writes nothing.
     * PARAM: h or result NULL. STATE: handle not initialised, nothing held. Caller: none. */
    SPL_Status ETH_RxGetCsum(const ETH_Handle *h, uint32_t *result);

    /* E12. *flags = DMASR (status bits and the read-only TPS / RPS / EBS fields). PARAM: flags NULL. Caller: none. */
    SPL_Status ETH_GetDmaStatus(uint32_t *flags);

    /* E13. Clears status bits: DMASR = mask (write 1 to clear, no read-modify-write). PARAM: a bit outside ETH_DMA_IRQ_MASK |
     * ETH_DMA_AIS | ETH_DMA_NIS (the read-only TPS / RPS / EBS fields included). Caller: clear NIS / AIS together with the
     * sources that set them (RM: sticky summary bits). */
    SPL_Status ETH_ClearDmaStatus(uint32_t mask);

    /* E14. Enables / disables interrupt sources in DMAIER (read-modify-write). NISE / AISE are derived: each summary enable is
     * set while one of its sources (RM DMAIER) is enabled. PARAM: a bit outside ETH_DMA_IRQ_MASK. Caller: NVIC. */
    SPL_Status ETH_IrqEnable(uint32_t mask);
    SPL_Status ETH_IrqDisable(uint32_t mask);

    /* E15. MACFFR = the ETH_FLAG_* filter (one full write) after a fixed >= 2 us delay sized for ETH_HCLK_MAX (ES0182
     * 2.16.6; no handle, so the delay is longer at lower HCLK). PARAM: unknown flag bit. Caller: none. */
    SPL_Status ETH_SetRxFilter(uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* STM32F4XX_ETH_H */
