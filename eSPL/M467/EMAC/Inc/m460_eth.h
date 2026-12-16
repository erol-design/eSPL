#ifndef M460_ETH_H
#define M460_ETH_H
/* Autometry ETH driver for the Nuvoton M460 series (M463 / M467): EMAC0 = Synopsys DWC Ethernet MAC 10/100 version 3.7
 * (Version register 0x1037, HW_Feature 0x4F0D6525), MAC + DMA, RMII only, one Tx and one Rx ring, enhanced 32-byte
 * descriptors (DMA Bus Mode ATDS = 1) in ring mode, one frame = one descriptor = one buffer. TRM: M463/M467 Series Technical
 * Reference Manual, chapter EMAC. Port of the Autometry STM32F4 ETH driver (same Synopsys core family, D-2: same API, same
 * contract rows E-nn; resources/SPL/STM32F4_SPL/STM32F4xx_ETH_Autometry/Docs/ETH_CONTRACT.md). M460 differences and
 * hardware facts: eSPL/M467/EMAC/Docs/ETH_CONTRACT_M460.md (M-nn rows).
 *
 * The BSP header emac_reg.h describes another (CAM based) Nuvoton EMAC and does not match this IP (ERR_CL_M46X_132): the
 * driver defines its own register map (ETH_GMAC_T below) and never uses EMAC_T.
 *
 * Rules for every API (as the F4 driver):
 *  - Return SPL_Status (eSPL/Common/Inc/spl_status.h). Order of answers: PARAM -> STATE -> BUSY / WOULD_BLOCK -> HW ->
 *    TIMEOUT. A failing call writes nothing, except SPL_ERR_TIMEOUT (the API comment says what was written).
 *  - Every argument and state check is a plain if, active in every build.
 *  - No static driver state: all state is in the caller's ETH_Handle. One instance (EMAC0).
 *  - Waits exist only for the software reset, MDIO, ETH_Stop and the Tx FIFO flush; each is bounded by cfg->poll_budget
 *    iterations of a register poll. Time of one iteration (ERR_CL_M46X_166): 7.5 .. 7.6 CPU cycles (two builds), M467 at
 *    HCLK 200 MHz, Arm Compiler 6 -O2, code in flash (Examples/M467_FixTest, ETHPOLL); a wait is at most
 *    poll_budget * cycles per iteration / HCLK (4 000 000 iterations: about 150 ms at 200 MHz). Another compiler, level
 *    or bus load changes the cycles per iteration: measure it there and size poll_budget from the longest wait needed
 *    (software reset, MDIO cycle about 30 us at the M-04 MDC clock).
 *  - M-05: the driver keeps a fixed delay of at least 2 us (derived from cfg->hclk_hz) before a write that may
 *    follow an earlier write to the same MAC register (0x0000 .. 0x0FFF) or to DMA Bus Mode / Operation Mode (the registers
 *    of the F4 erratum table ES0182 2.16.6, CSR clock domain crossing of the same Synopsys core; Nuvoton publishes no M460
 *    errata, the workaround is kept as a defensive rule). DMA Status, Interrupt Enable and the poll demand registers are
 *    in the HCLK domain, not in that table, and get no delay (ERR_CL_M46X_169).
 *  - Store-and-forward in both directions is fixed (Operation Mode TSF = RSF = 1). Checksum offload is optional
 *    (ETH_Config.offload); no PTP, PMT, EEE, VLAN, flow control or jumbo frames. The MAC adds the CRC and pads short frames.
 *
 * Caller (not checked by the driver unless a status says so):
 *  - Pins (RMII, NuMaker-M467HJ): PE8 MDC, PE9 MDIO, PE10 TXD0, PE11 TXD1, PE12 TX_EN, PC8 REF_CLK, PC7 RXD0, PC6 RXD1,
 *    PA7 CRS_DV, PA6 RX_ER (board schematic decides). GPIO clocks on, high slew rate.
 *  - Clock and reset order (M-02): SYS_ResetModule(EMAC0_RST) (or IPRST0.EMAC0RST 1 -> 0), CLK_EnableModuleClock(
 *    EMAC0_MODULE), then ETH_Init. There is no MII / RMII select register: the M460 EMAC is RMII only (M-01). The PHY's
 *    50 MHz REF_CLK must reach PC8: without it the software reset never ends (ETH_Init answers SPL_ERR_TIMEOUT).
 *  - Memory: rings, Rx buffers and Tx buffers in SRAM (ETH_SRAM_START .. ETH_SRAM_END - 1 = 0x2000_0000 .. 0x2007_FFFF),
 *    rings and Rx buffers 4-byte aligned. ETH_Init, ETH_TxSubmit(2) and ETH_RxSwap answer SPL_ERR_PARAM for a range
 *    outside it (ERR_CL_M46X_167: a flash pbuf would otherwise be queued). The M460 has no data cache; the driver orders
 *    its descriptor writes with __DMB() / __DSB().
 *  - NVIC (EMAC0_TXRX_IRQn) and the handler are the caller's; polling without interrupts (lwIP NO_SYS) works.
 *  - PHY reset, auto-negotiation, link, speed and duplex are the application's; it reads them over MDIO and calls
 *    ETH_SetLink before ETH_Start. After ETH_Init the MAC is at its reset speed (10 Mbit/s, half duplex).
 *  - cfg->hclk_hz must be the real HCLK (the CSR clock, M-03): it selects the MDC divider and sizes the M-05 delay.
 *  - Calls on one handle are not reentrant: one context (main loop or one ISR level) owns the handle.
 *
 * Usage: ETH_Init, (PHY over MDIO), ETH_SetLink, ETH_Start, then ETH_TxSubmit / ETH_TxReclaim / ETH_RxPoll /
 * ETH_RxRelease; ETH_Stop (link lost) -> ETH_SetLink -> ETH_Start. Recovery after ETH_DMA_FBE, a stopped process or an
 * ETH_Stop / ETH_Init timeout: ETH_Abort, then ETH_Init (software reset); the driver does not recover by itself. */
#include <stdint.h>
#include "NuMicro.h"
#include "spl_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* EMAC0 register map (TRM EMAC register map, base 0x4001_2000). Field names follow the F4 driver (RM0090 names) where the
 * register is the same Synopsys register; M460 offsets. Only the registers the driver uses are named. */
typedef struct
{
    volatile uint32_t MACCR;     /* 0x0000 Register 0 MAC Configuration, reset 0x0000 8000 */
    volatile uint32_t MACFFR;    /* 0x0004 Register 1 MAC Frame Filter */
    volatile uint32_t MACHTHR;   /* 0x0008 Register 2 Hash Table High */
    volatile uint32_t MACHTLR;   /* 0x000C Register 3 Hash Table Low */
    volatile uint32_t MACMIIAR;  /* 0x0010 Register 4 GMII Address (CR field 5:2, M-04) */
    volatile uint32_t MACMIIDR;  /* 0x0014 Register 5 GMII Data */
    volatile uint32_t MACFCR;    /* 0x0018 Register 6 Flow Control */
    volatile uint32_t MACVLANTR; /* 0x001C Register 7 VLAN Tag */
    volatile uint32_t MACVER;    /* 0x0020 Register 8 Version (read only, 0x0000 1037) */
    volatile uint32_t MACDBGR;   /* 0x0024 Register 9 Debug (read only; F4: offset 0x34, M-06) */
    volatile uint32_t MACRWUFFR; /* 0x0028 Register 10 Remote Wake-up Frame Filter */
    volatile uint32_t MACPMTCSR; /* 0x002C Register 11 PMT Control and Status */
    volatile uint32_t MACLPICSR; /* 0x0030 Register 12 LPI Control and Status */
    volatile uint32_t MACLPITCR; /* 0x0034 Register 13 LPI Timers Control */
    volatile uint32_t MACSR;     /* 0x0038 Register 14 Interrupt status (TSIS 9, PMTIS 3, M-07) */
    volatile uint32_t MACIMR;    /* 0x003C Register 15 Interrupt Mask (TSIM 9, PMTIM 3) */
    volatile uint32_t MACA0HR;   /* 0x0040 Register 16 MAC Address0 High, reset 0x8000 FFFF */
    volatile uint32_t MACA0LR;   /* 0x0044 Register 17 MAC Address0 Low */
    uint32_t RESERVED0[1006];    /* 0x0048 .. 0x0FFF: address 1..7, watchdog, time stamp, PPS (not used) */
    volatile uint32_t DMABMR;    /* 0x1000 Register 1000 Bus Mode, reset 0x0002 0100 */
    volatile uint32_t DMATPDR;   /* 0x1004 Transmit Poll Demand */
    volatile uint32_t DMARPDR;   /* 0x1008 Receive Poll Demand */
    volatile uint32_t DMARDLAR;  /* 0x100C Receive Descriptor List Address */
    volatile uint32_t DMATDLAR;  /* 0x1010 Transmit Descriptor List Address */
    volatile uint32_t DMASR;     /* 0x1014 Status */
    volatile uint32_t DMAOMR;    /* 0x1018 Operation Mode */
    volatile uint32_t DMAIER;    /* 0x101C Interrupt Enable */
    volatile uint32_t DMAMFBOCR; /* 0x1020 Missed Frame and Buffer Overflow Counter (read clears) */
    volatile uint32_t DMARSWTR;  /* 0x1024 Receive Interrupt Watchdog Timer */
    uint32_t RESERVED1;          /* 0x1028 */
    volatile uint32_t DMAAHBSR;  /* 0x102C AHB Status */
    uint32_t RESERVED2[6];       /* 0x1030 .. 0x1047 */
    volatile uint32_t DMACHTDR;  /* 0x1048 Current Host Transmit Descriptor */
    volatile uint32_t DMACHRDR;  /* 0x104C Current Host Receive Descriptor */
    volatile uint32_t DMACHTBAR; /* 0x1050 Current Host Transmit Buffer Address */
    volatile uint32_t DMACHRBAR; /* 0x1054 Current Host Receive Buffer Address */
    volatile uint32_t DMAHWFR;   /* 0x1058 HW Feature (read only, 0x4F0D 6525) */
} ETH_GMAC_T;

#define ETH_GMAC_BASE 0x40012000UL /* EMAC_BASE of m460.h (PERIPH_BASE + 0x12000) */
#ifndef ETH_GMAC
#define ETH_GMAC ((ETH_GMAC_T *)ETH_GMAC_BASE)
#endif

/* DMA descriptor, enhanced format (32 bytes, Bus Mode ATDS = 1, DSL = 0). Words 0..3 have the normal descriptor meaning;
 * RDES4 carries the extended receive status (checksum engine), TDES4..7 / RDES5..7 are reserved or PTP time stamps (not
 * used). Same layout as the F4 driver (F-18 there): one format for every configuration. Ring mode: TER / RER mark the last
 * descriptor. Rings must be 4-byte aligned. */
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

/* ETH_Config.flags and ETH_SetRxFilter flags (MAC Frame Filter). Default (0): unicast to MAC address 0, every broadcast,
 * multicast rejected (perfect filter, no hash). */
#define ETH_FLAG_PROMISC 0x1U       /* PR (bit 0): pass every frame */
#define ETH_FLAG_ALL_MULTICAST 0x2U /* PM (bit 4): pass every multicast frame */
#define ETH_FLAG_NO_BROADCAST 0x4U  /* DBF (bit 5): reject broadcast frames */
#define ETH_FLAG_MASK 0x7U

/* ETH_Config.offload (HW_Feature TXCOESEL = 1, RXTYP2COE = 1: type 2 receive checksum engine, M-08). Default (0): every
 * checksum is the software's.
 * ETH_OFFLOAD_TX_CSUM: every queued frame has TDES0.CIC = 11 (IPv4 header + TCP / UDP / ICMP with pseudo-header; ICMP over
 * IPv4: the field must be 0x0000). Frames <= ETH_FRAME_MAX and Tx store-and-forward (fixed) hold the engine's
 * precondition. A checksum engine error (TDES0 IHE bit 16, IPE bit 12) is part of TDES0.ES: ETH_TxReclaim answers
 * SPL_ERR_HW. IPv4-only stacks: an IPv6 sender should not use this flag (F4 erratum of the same core).
 * ETH_OFFLOAD_RX_CSUM: MAC Configuration IPC = 1, the engine reports in RDES4 (valid with RDES0.ESA = 1); Operation Mode
 * DT = 1, so a frame whose only error is a checksum error is delivered with its status. ETH_RxPoll answers SPL_OK for it
 * and ETH_RxGetCsum answers BAD. Frame Filter PCF = 00 drops control frames; ETH_RxGetCsum answers OK only for type
 * 0x0800. */
#define ETH_OFFLOAD_TX_CSUM 0x1U
#define ETH_OFFLOAD_RX_CSUM 0x2U
#define ETH_OFFLOAD_MASK 0x3U

/* ETH_RxGetCsum results */
#define ETH_RXCSUM_NONE 0U /* not checked: offload off, error frame, no extended status, not IPv4, fragment, other protocol */
#define ETH_RXCSUM_OK 1U   /* IPv4 frame, header checksum and TCP / UDP / ICMP checksum checked and correct */
#define ETH_RXCSUM_BAD 2U  /* RDES4 IPPE (payload checksum or length), or IPHE with IPV4PR / IPV6PR (header) */

/* SRAM reachable by the EMAC DMA and accepted for rings and buffers: [ETH_SRAM_START, ETH_SRAM_END). Overridable only for
 * host tests (the model's memory is elsewhere). */
#ifndef ETH_SRAM_START
#define ETH_SRAM_START 0x20000000UL
#endif
#ifndef ETH_SRAM_END
#define ETH_SRAM_END 0x20080000UL
#endif

/* Frame and ring limits of the driver (no VLAN insertion, no jumbo frames). */
#define ETH_FRAME_MIN 14U        /* ETH_TxSubmit: destination + source + type */
#define ETH_FRAME_MAX 1514U      /* destination + source + type + payload, without CRC */
#define ETH_RX_FL_MIN 64U        /* RDES0.FL range accepted by ETH_RxPoll (with CRC) */
#define ETH_RX_FL_MAX 1522U
#define ETH_RING_MIN 2U
#define ETH_RING_MAX 1024U
#define ETH_RXBUF_MIN 1524U      /* a whole frame (1522 with CRC) fits one buffer: no split frames */
#define ETH_RXBUF_MAX 8188U      /* RDES1.RBS1 is 13 bits; multiple of 4 */
#define ETH_HCLK_MIN 20000000UL  /* MDC divider table (M-04) */
#define ETH_HCLK_MAX 200000000UL /* M460 maximum HCLK (datasheet); the CR table goes to 300 MHz */

/* ETH_GetDmaStatus / ETH_ClearDmaStatus / ETH_IrqEnable / ETH_IrqDisable masks (DMA Status / Interrupt Enable bits; same
 * positions as the F4 DMASR / DMAIER). */
#define ETH_DMA_TI 0x00000001U  /* TI: a frame was sent (TDES0.IC) */
#define ETH_DMA_TPS 0x00000002U /* TPS: Tx process stopped */
#define ETH_DMA_TBU 0x00000004U /* TU: Tx buffer unavailable (ring empty, Tx DMA suspended) */
#define ETH_DMA_TJT 0x00000008U /* TJT: Tx jabber timeout */
#define ETH_DMA_RO 0x00000010U  /* OVF: Rx FIFO overflow */
#define ETH_DMA_TU 0x00000020U  /* UNF: Tx underflow */
#define ETH_DMA_RI 0x00000040U  /* RI: a frame was received */
#define ETH_DMA_RBU 0x00000080U /* RU: Rx buffer unavailable (ring full: frames are lost) */
#define ETH_DMA_RPS 0x00000100U /* RPS: Rx process stopped */
#define ETH_DMA_RWT 0x00000200U /* RWT: Rx watchdog timeout */
#define ETH_DMA_ETI 0x00000400U /* ETI: early Tx interrupt */
#define ETH_DMA_FBE 0x00002000U /* FBI: fatal bus error (recovery: ETH_Abort + ETH_Init) */
#define ETH_DMA_ERI 0x00004000U /* ERI: early Rx interrupt */
#define ETH_DMA_AIS 0x00008000U /* abnormal interrupt summary (status only, sticky: clear it with its sources) */
#define ETH_DMA_NIS 0x00010000U /* normal interrupt summary (status only, sticky: clear it with its sources) */
#define ETH_DMA_IRQ_MASK                                                                                                    \
    (ETH_DMA_TI | ETH_DMA_TPS | ETH_DMA_TBU | ETH_DMA_TJT | ETH_DMA_RO | ETH_DMA_TU | ETH_DMA_RI | ETH_DMA_RBU |           \
     ETH_DMA_RPS | ETH_DMA_RWT | ETH_DMA_ETI | ETH_DMA_FBE | ETH_DMA_ERI)
/* Read-only fields of the ETH_GetDmaStatus word: TS (22:20, Tx process state), RS (19:17, Rx process state), EB (25:23). */
#define ETH_DMASR_TPS_MASK 0x00700000U
#define ETH_DMASR_RPS_MASK 0x000E0000U

/* TDES0 of a reclaimed Tx descriptor (ETH_TxReclaim *status) and RDES0 of a polled Rx descriptor (ETH_RxPoll *status). */
#define ETH_TDES0_ES 0x00008000U /* error summary */
#define ETH_TDES0_UF 0x00000002U /* underflow */
#define ETH_RDES0_FL_POS 16U     /* frame length 29:16, with CRC */
#define ETH_RDES0_FL_MASK 0x3FFF0000U
#define ETH_RDES0_ES 0x00008000U /* error summary */
#define ETH_RDES0_DE 0x00004000U /* descriptor error: frame truncated, the DMA owned no next descriptor */
#define ETH_RDES0_FS 0x00000200U
#define ETH_RDES0_LS 0x00000100U
#define ETH_RDES0_CE 0x00000002U /* CRC error */

typedef struct
{
    uint8_t mac[6];        /* MAC address 0: unicast (bit 0 of mac[0] = 0), not all zero; mac[0] is the first byte on the wire */
    uint8_t reserved[2];   /* padding to a 32-bit boundary; ignored */
    uint32_t hclk_hz;      /* HCLK in Hz, ETH_HCLK_MIN .. ETH_HCLK_MAX: MDC divider (M-04) and the M-05 delay */
    uint32_t poll_budget;  /* iterations for the reset, MDIO, ETH_Stop and Tx FIFO flush waits; > 0 (time: file head) */
    ETH_Desc *tx_ring;     /* tx_count descriptors, 4-byte aligned, SRAM */
    uint32_t tx_count;     /* ETH_RING_MIN .. ETH_RING_MAX; up to tx_count frames in flight */
    ETH_Desc *rx_ring;     /* rx_count descriptors, 4-byte aligned, SRAM */
    uint32_t rx_count;     /* ETH_RING_MIN .. ETH_RING_MAX */
    uint8_t *rx_buf;       /* rx_count buffers of rx_buf_size bytes, back to back, 4-byte aligned, SRAM; ignored (any
                            * value, not checked) when rx_bufs is set (ERR_CL_M46X_177) */
    uint32_t rx_buf_size;  /* multiple of 4, ETH_RXBUF_MIN .. ETH_RXBUF_MAX (whole frame + CRC in one buffer) */
    uint32_t flags;        /* ETH_FLAG_* */
    uint32_t offload;      /* ETH_OFFLOAD_* (0: none) */
    uint8_t **rx_bufs;     /* NULL: Rx buffers from rx_buf. Otherwise a table of rx_count buffer pointers in the caller's
                            * memory: entry i is descriptor i's buffer. The driver reads it at every ring reset (ETH_Init,
                            * ETH_Stop) and at ETH_RxRelease, and writes it only in ETH_RxSwap. The caller fills it once
                            * before the first ETH_Init and keeps it across ETH_Abort / ETH_Init. */
} ETH_Config;

/* Driver state in the caller's memory. Fields are private; the LAN port reads running, rx_held, rx_bufs, tx_head,
 * tx_count, tx_used, tx_cic and rx_buf_size. Zero it before the first ETH_Init. */
typedef struct
{
    uint32_t magic;       /* valid after ETH_Init; cleared by ETH_Abort and at the start of ETH_Init */
    uint32_t rings_stale; /* 1: ETH_Stop timed out, rings untouched; ETH_Start refused until ETH_Init */
    uint32_t running;     /* 1 between ETH_Start and ETH_Stop / ETH_Abort */
    uint32_t poll_budget;
    uint32_t cdc_loops;   /* M-05 delay: loop iterations for >= 2 us at hclk_hz */
    uint32_t mdc_cr;      /* GMII Address CR field value (already shifted) */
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
    uint32_t maccr_base;  /* MAC Configuration without TE / RE / FES / DM (IPC with ETH_OFFLOAD_RX_CSUM) */
    uint32_t dmaomr_base; /* Operation Mode without ST / SR / FTF (DT with ETH_OFFLOAD_RX_CSUM) */
    uint32_t tx_cic;      /* TDES0.CIC bits ORed into every queued frame (ETH_OFFLOAD_TX_CSUM) */
    uint32_t rx_ipc;      /* 1: IPC set by ETH_Init (ETH_OFFLOAD_RX_CSUM) */
} ETH_Handle;

    /* E02. Software reset (Bus Mode SWR, wait), then in DMA initialisation order: Bus Mode, Interrupt Enable = 0, rings (Rx
     * OWN last) and the list address registers, MAC Interrupt Mask = TSIM | PMTIM (M-07), MAC Address0 high / low, Frame
     * Filter, MAC Configuration, Operation Mode last; each register once. TE, RE, ST, SR stay 0 (ETH_Start). MAC
     * Configuration: 10 Mbit/s half duplex, bit 15 kept 1 (reset value), IPC = 1 only with ETH_OFFLOAD_RX_CSUM, no pad / CRC
     * strip. Operation Mode: TSF = RSF = OSF = 1, FEF = 0, DT = 1 only with ETH_OFFLOAD_RX_CSUM.
     * PARAM: h or cfg NULL, MAC multicast or zero, hclk_hz outside ETH_HCLK_MIN .. ETH_HCLK_MAX, poll_budget 0, a ring or
     * buffer NULL, not 4-byte aligned or not wholly in SRAM (ETH_SRAM_START .. ETH_SRAM_END), a count outside ETH_RING_MIN .. ETH_RING_MAX, rx_buf_size outside
     * ETH_RXBUF_MIN .. ETH_RXBUF_MAX or not a multiple of 4, unknown flags or offload bits. STATE: CLK AHBCLK0.EMAC0CKEN = 0,
     * SYS IPRST0.EMAC0RST = 1, or MAC Configuration TE / RE or Operation Mode ST / SR set (stop or abort first).
     * TIMEOUT: the reset did not end within poll_budget (no REF_CLK?). State on failure: Bus Mode SWR was written, the
     * handle is invalid (magic cleared); nothing else was written. */
    SPL_Status ETH_Init(ETH_Handle *h, const ETH_Config *cfg);

    /* E03 / M-11. Clears DMA Status UNF and TU (a Tx underflow status left by ETH_Stop would keep the Tx DMA suspended),
     * then in the TRM initialisation order: MAC transmitter on (TE = 1), DMA started (ST = SR = 1, one write) with an Rx
     * poll demand, MAC receiver on last (TE = RE = 1). A >= 2 us delay precedes each of the three MAC Configuration /
     * Operation Mode writes (M-05). PARAM: h NULL. STATE: handle not initialised, already running, or
     * rings_stale. Caller: ETH_SetLink with the PHY's speed / duplex before the first start. */
    SPL_Status ETH_Start(ETH_Handle *h);

    /* E04. Stops in this order: (1) ST = 0, (2) wait Tx process state stopped (not suspended), (3) wait the Tx path idle in
     * the Debug register, (4) TE = RE = 0, (5) wait Debug RXFSTS = 00, (6) SR = 0, (7) Tx FIFO flush only with the Tx path
     * idle, wait FTF = 0, (8) wait both process states stopped; then the rings and indices return to the start state:
     * queued Tx frames and unread Rx frames are dropped, Tx buffers are not returned. FES / DM are kept. PARAM: h NULL.
     * STATE: not running. TIMEOUT: a wait exceeded poll_budget; the register steps (4) and (6) are still written, no later
     * wait and no flush, the rings are NOT touched, running = 0 and rings_stale = 1. Recovery: ETH_Abort, ETH_Init.
     * On SPL_OK every DMA Status event flag (and NIS / AIS) is cleared after step (8) (ERR_CL_M46X_168); DMA Interrupt
     * Enable is kept: the enabled sources are active again after ETH_Start. Worst case time: 5 waits of poll_budget. */
    SPL_Status ETH_Stop(ETH_Handle *h);

    /* E16. Forced stop for recovery: after a >= 2 us delay ST = SR = 0 (skipped while a Tx FIFO flush is still running) and
     * TE = RE = 0, without waiting, then DMA Interrupt Enable = 0 and every DMA Status flag cleared (ERR_CL_M46X_168: no
     * EMAC0 interrupt on the invalid handle); the handle becomes invalid. PARAM: h NULL. STATE: handle not initialised. */
    SPL_Status ETH_Abort(ETH_Handle *h);

    /* E05. MAC Configuration FES (1 = 100 Mbit/s) and DM (1 = full duplex), one write after a >= 2 us delay.
     * PARAM: h NULL, speed_mbps not 10 or 100, full_duplex > 1. STATE: handle not initialised, running, or any of TE / RE,
     * ST / SR set. */
    SPL_Status ETH_SetLink(const ETH_Handle *h, uint32_t speed_mbps, uint32_t full_duplex);

    /* E06 / E07. Clause 22 MDIO through GMII Address / GMII Data. PARAM: h NULL, val NULL (read), phy > 31, reg > 31.
     * STATE: handle not initialised. BUSY: GB = 1 at the call (nothing written). TIMEOUT: GB did not clear within
     * poll_budget; on a read *val is not written. */
    SPL_Status ETH_MdioRead(const ETH_Handle *h, uint32_t phy, uint32_t reg, uint16_t *val);
    SPL_Status ETH_MdioWrite(const ETH_Handle *h, uint32_t phy, uint32_t reg, uint16_t val);

    /* E08. Queues one frame of len bytes (ETH_FRAME_MIN .. ETH_FRAME_MAX, without CRC), no copy: TDES2 = buf, TDES1 = len,
     * TDES3 = 0, __DMB, TDES0 = OWN | IC | LS | FS (| CIC = 11 | TER on the last descriptor) in one write, __DSB, then a Tx
     * poll demand on every call. PARAM: h or buf NULL, len out of range, [buf, buf + len) not in SRAM. STATE: handle not initialised or not running.
     * WOULD_BLOCK: the next descriptor is owned by the DMA or not yet reclaimed; nothing written. */
    SPL_Status ETH_TxSubmit(ETH_Handle *h, const uint8_t *buf, uint32_t len);

    /* E18. Queues one frame held in two buffers (ring mode buffer 2: TDES3 = buf2, TDES1.TBS2 = len2). PARAM: h, buf or buf2
     * NULL, len or len2 0, len + len2 outside ETH_FRAME_MIN .. ETH_FRAME_MAX, a buffer not in SRAM. STATE / WOULD_BLOCK:
     * as E08. */
    SPL_Status ETH_TxSubmit2(ETH_Handle *h, const uint8_t *buf, uint32_t len, const uint8_t *buf2, uint32_t len2);

    /* E09. Returns the oldest finished Tx buffer and its TDES0 status word (also on SPL_OK). PARAM: an argument NULL. STATE:
     * handle not initialised. WOULD_BLOCK: none in flight, or the oldest is still owned by the DMA. HW: TDES0.ES = 1; the
     * buffer is returned and the descriptor freed anyway. */
    SPL_Status ETH_TxReclaim(ETH_Handle *h, const uint8_t **buf, uint32_t *status);

    /* E10. Next received frame, no copy: *buf, *len = FL - 4, *status = RDES0. PARAM: an argument NULL. STATE: handle not
     * initialised, not running, or a polled frame is still held. WOULD_BLOCK: the next descriptor is owned by the DMA. HW:
     * RDES0 ES or DE set, FS and LS not both set, or FL outside ETH_RX_FL_MIN .. ETH_RX_FL_MAX: *len = 0, *buf and *status
     * set. Exception with ETH_OFFLOAD_RX_CSUM: ES only from a checksum error is answered SPL_OK.
     * Caller: ETH_RxRelease after every SPL_OK and SPL_ERR_HW answer. */
    SPL_Status ETH_RxPoll(ETH_Handle *h, uint8_t **buf, uint32_t *len, uint32_t *status);

    /* E11. Gives the held Rx descriptor back to the DMA (RDES1 / RDES2 rewritten, __DMB, RDES0 = OWN, __DSB) and gives an Rx
     * poll demand. PARAM: h NULL. STATE: handle not initialised, not running or nothing held. */
    SPL_Status ETH_RxRelease(ETH_Handle *h);

    /* E19. Zero-copy receive: hands the held frame's buffer to the caller and puts buf in its place (rx_bufs[descriptor] =
     * buf). PARAM: h or buf NULL, buf not 4-byte aligned, [buf, buf + rx_buf_size) not in SRAM. STATE: handle not initialised, not running, no rx_bufs table,
     * nothing held, or already swapped for this frame. */
    SPL_Status ETH_RxSwap(ETH_Handle *h, uint8_t *buf);

    /* E20. 1 when ETH_RxPoll would find a frame, else 0 (also for h NULL or not initialised). Writes nothing. */
    uint32_t ETH_RxReady(const ETH_Handle *h);

    /* E21. 1 when ETH_TxReclaim would return a frame, else 0 (also for h NULL or not initialised). Writes nothing. */
    uint32_t ETH_TxDone(const ETH_Handle *h);

    /* E17. *result = ETH_RXCSUM_NONE / OK / BAD for the held frame (rules as the F4 driver E17). PARAM: h or result NULL.
     * STATE: handle not initialised, nothing held. */
    SPL_Status ETH_RxGetCsum(const ETH_Handle *h, uint32_t *result);

    /* Calls without a handle (E12 .. E15): STATE when the EMAC0 clock is off (CLK AHBCLK0.EMAC0CKEN = 0) or its reset is
     * held (SYS IPRST0.EMAC0RST = 1); nothing read or written (ERR_CL_M46X_178: a write was lost and SPL_OK returned).
     *
     * E12. *flags = DMA Status. PARAM: flags NULL. STATE: EMAC0 clock off or in reset. */
    SPL_Status ETH_GetDmaStatus(uint32_t *flags);

    /* E13. DMA Status = mask (write 1 to clear). PARAM: a bit outside ETH_DMA_IRQ_MASK | ETH_DMA_AIS | ETH_DMA_NIS. STATE:
     * EMAC0 clock off or in reset. */
    SPL_Status ETH_ClearDmaStatus(uint32_t mask);

    /* E14. Enables / disables sources in DMA Interrupt Enable (read-modify-write); NIE / AIE are derived from the sources.
     * ETH_IrqDisable then clears the disabled sources' DMA Status flags, and NIS / AIS when no source of that group stays
     * enabled (ERR_CL_M46X_170): a pending event of a disabled source is dropped. PARAM: a bit outside ETH_DMA_IRQ_MASK.
     * STATE: EMAC0 clock off or in reset. */
    SPL_Status ETH_IrqEnable(uint32_t mask);
    SPL_Status ETH_IrqDisable(uint32_t mask);

    /* E15. Frame Filter = the ETH_FLAG_* filter (one full write) after a >= 2 us delay sized for ETH_HCLK_MAX. PARAM:
     * unknown flag bit. STATE: EMAC0 clock off or in reset. */
    SPL_Status ETH_SetRxFilter(uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* M460_ETH_H */
