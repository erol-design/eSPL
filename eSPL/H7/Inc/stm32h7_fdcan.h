#ifndef STM32H7_FDCAN_H
#define STM32H7_FDCAN_H
/* FDCAN driver, v0.6 slices A and B: instances, CCU, configuration state machine, bit timing, FDCAN_Init,
 * filters, Rx FIFO / Rx buffers, Tx (Docs/v0.6_FDCAN_CONTRACT.md). RM0433 Rev 9 section 56. Later slices
 * add flags, interrupts, errors, bus-off recovery and test modes.
 *
 * Caller duties (not checked by the driver): bus clock (RCC_EnablePeriphClock(RCC_PERIPH_FDCAN), one bit
 * for both instances), the FDCAN kernel clock selector (RCC_D2CCIP1R.FDCANSEL: HSE reset, PLL1_Q, PLL2_Q;
 * the RCC API follows in this slice set), GPIO alternate functions and the transceiver pins, NVIC lines
 * (FDCAN1_IT0 = 19, FDCAN2_IT0 = 20, FDCAN1_IT1 = 21, FDCAN2_IT1 = 22), message RAM layout from
 * FDCAN_RamPlan, serializing all calls of one instance (task and ISR). The driver has no wait loop: after
 * FDCAN_RequestInit, FDCAN_EnterConfig and FDCAN_LeaveInit the caller polls FDCAN_InitState (the INIT bit
 * follows a write with a delay, RM CCCR note).
 *
 * Configuration states of an instance: RUNNING (INIT = 0), STOPPED (INIT = 1, CCE = 0) and CONFIG
 * (INIT = 1, CCE = 1). The protected registers (DBTP, NBTP, TDCR, GFC, SIDFC, XIDFC, XIDAM, RXF0C, RXF1C,
 * RXBC, RXESC, TXBC, TXESC and the CCCR bits FDOE / BRSE / DAR / TEST / MON / ASM) are written only in
 * CONFIG. Entering CONFIG clears TXBRP / TXBTO / TXBCF / HPMS / RXFnS / TXFQS (RM 56.4.1), so
 * FDCAN_RequestInit and FDCAN_EnterConfig answer SPL_BUSY while a transmission is pending (abort it
 * first). FDCAN_Init needs the CCU bypass set up by FDCAN_CcuInit (FDCAN1 in CONFIG). */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"
#include "stm32h7_fdcan_layout.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Non-matching frame handling. REJECT is 0 on purpose: a zero-initialised FDCAN_InitTypeDef rejects what no
 * filter matches (CAN-03d); the driver maps the value to the GFC.ANFS / ANFE codes (REJECT 10, FIFO0 00,
 * FIFO1 01). */
#define FDCAN_NONMATCH_REJECT 0U
#define FDCAN_NONMATCH_FIFO0 1U
#define FDCAN_NONMATCH_FIFO1 2U

typedef struct
{
    FDCAN_BitTiming t; /* nominal or data timing, see FDCAN_CalcBitTiming */
    uint8_t tdc;       /* data phase: transceiver delay compensation 0 / 1 (DBTP.TDC) */
    uint8_t tdco;      /* TDCR.TDCO 0..127 */
    uint8_t tdcf;      /* TDCR.TDCF 0..127 */
    uint8_t reserved;  /* 0 */
} FDCAN_DataTiming;

typedef struct
{
    FDCAN_BitTiming nominal; /* required */
    FDCAN_DataTiming data;   /* used when fd != 0 */
    uint8_t fd;              /* CCCR.FDOE: CAN FD operation */
    uint8_t brs;             /* CCCR.BRSE: bit rate switching (needs fd) */
    uint8_t nonmatch_std;    /* FDCAN_NONMATCH_* for standard frames (0 = REJECT) */
    uint8_t nonmatch_ext;    /* FDCAN_NONMATCH_* for extended frames */
    uint8_t reject_remote_std; /* GFC.RRFS 0 / 1 */
    uint8_t reject_remote_ext; /* GFC.RRFE 0 / 1 */
    uint8_t reserved[2];     /* 0 */
} FDCAN_InitTypeDef;

/* FDCAN-2. Clock calibration unit bypass: CCFG = BCC | CDIV (the other CCFG fields are kept). The divider
 * is 1 for cdiv_code 0 and 2 * cdiv_code for 1..15 (RM 56.7.2: 1, 2, 4, 6 ... 30). The time quantum clock
 * is ker_hz / divider and must not exceed pclk1_hz (RM). Needs FDCAN1 in CONFIG (INIT = 1, CCE = 1): the
 * CCU registers are write protected until then, so the caller reaches CONFIG with FDCAN_RequestInit,
 * FDCAN_EnterConfig on FDCAN1 even when only FDCAN2 is used. PARAM: cdiv_code above 15, ker_hz or
 * pclk1_hz 0, ker_hz / divider above pclk1_hz. STATE: FDCAN1 not in CONFIG; the bus clock is off.
 * HW: CCFG read back differs (HW-180). Writes nothing on an error. */
/* Level: PARAM[F] STATE[F,r] HW[r] */
SPL_Status FDCAN_CcuInit(uint32_t cdiv_code, uint32_t ker_hz, uint32_t pclk1_hz);

/* Time quantum clock for a divider code (ker_hz / divider); 0 for a code above 15. Pure. */
uint32_t FDCAN_CcuClock(uint32_t cdiv_code, uint32_t ker_hz);

/* State machine (see the header comment). PARAM: instance is not FDCAN1 / FDCAN2.
 * FDCAN_RequestInit: RUNNING -> STOPPED request (CCCR.INIT = 1, no read back: use FDCAN_InitState);
 *   already INIT = 1: OK, no write. BUSY: INIT = 0 and TXBRP != 0 (abort first).
 * FDCAN_InitState: one CCCR read: *init = INIT, *cce = CCE. PARAM: NULL pointers.
 * FDCAN_EnterConfig: STOPPED -> CONFIG (CCCR.CCE = 1, read back). STATE: INIT = 0 (RequestInit and
 *   FDCAN_InitState first). BUSY: TXBRP != 0. HW: CCE does not read back as 1. Already CONFIG: OK.
 * FDCAN_LeaveInit: STOPPED / CONFIG -> RUNNING (INIT and CCE cleared; the hardware clears CCE with INIT);
 *   already RUNNING: OK. The caller confirms with FDCAN_InitState (init == 0). */
/* Level: PARAM[F] BUSY[r] */
SPL_Status FDCAN_RequestInit(FDCAN_GlobalTypeDef *can);
/* Level: PARAM[F] */
SPL_Status FDCAN_InitState(FDCAN_GlobalTypeDef *can, uint32_t *init, uint32_t *cce);
/* Level: PARAM[F] STATE[F] HW[r] BUSY[r] */
SPL_Status FDCAN_EnterConfig(FDCAN_GlobalTypeDef *can);
/* Level: PARAM[F] */
SPL_Status FDCAN_LeaveInit(FDCAN_GlobalTypeDef *can);

/* FDCAN-4 / FDCAN-5. Nominal (NBTP) and data (DBTP, TDCR) bit timing. Need CONFIG. Every field is range
 * checked (FDCAN_BitTimingValid) and written masked and shifted; the registers are read back. PARAM:
 * NULL, a timing outside its limits, data TDCO / TDCF above 127, TDC above 1. STATE: not CONFIG; for the
 * data timing: the data bit rate would be below the nominal one (NBTP is read; same time quantum clock).
 * HW: a register does not read back the written value. */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status FDCAN_SetNominalTiming(FDCAN_GlobalTypeDef *can, const FDCAN_BitTiming *t);
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status FDCAN_SetDataTiming(FDCAN_GlobalTypeDef *can, const FDCAN_DataTiming *t);

/* FDCAN-8. Configures one instance from a plan (FDCAN_RamPlan output of THIS instance: plan1 for FDCAN1,
 * plan2 for FDCAN2) and cfg. Needs STOPPED or CONFIG (INIT = 1; RUNNING is STATE), the FDCAN bus clock on,
 * ENDN reading 0x87654321 and the CCU bypass set (CCFG.BCC = 1). Steps: CCE = 1 (read back), CCCR written
 * once masked (NISO, PXHD, EFBI, TXP, DAR, ASM, CSR, TEST, MON cleared; FDOE / BRSE from cfg), nominal and
 * (fd) data timing, GFC (reject by default), XIDAM = 0x1FFFFFFF, the plan sections in SIDFC, XIDFC, RXF0C
 * (blocking mode, watermark), RXF1C, RXBC, RXESC, TXBC, TXESC; the instance's message RAM sections are
 * zeroed word by word and every filter disabled (standard SFT = 11, extended EFEC = 000); NDAT1 / NDAT2
 * and IR cleared; IE, ILS, ILE, TXBTIE, TXBCIE = 0. TXEFC, TSCC and TOCC are not touched. The instance
 * stays in CONFIG; start it with FDCAN_LeaveInit. PARAM: NULL, a timing outside its limits, an enum above
 * its range, brs without fd, a plan that does not describe a valid request or that overlaps the sections
 * the OTHER instance has in its registers (its Rx buffer count is not stored by the hardware, so only
 * its Rx buffer start is compared), plan words outside 2560, nonmatch_std / nonmatch_ext routed into an Rx FIFO the
 * plan has with 0 elements (the frames would be lost without a flag). STATE: INIT = 0; bus clock off; CCU not
 * bypassed. BUSY: TXBRP != 0. HW: ENDN mismatch or a register that does not read back. */
/* Level: PARAM[F] STATE[F] HW[r] BUSY[r] */
SPL_Status FDCAN_Init(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan,
                      const FDCAN_InitTypeDef *cfg);

/* ---- v0.6 slice B: filters, Rx, Tx ---- */

/* Filter type (SFT / EFT). RANGE: id1 .. id2 (id1 <= id2). DUAL: id1 or id2. MASK: classic, id1 is the
 * filter and id2 the mask (a 1 bit in the mask must match). RANGE_NOMASK: extended filters only, range
 * without XIDAM (the driver sets XIDAM to all ones, so it equals RANGE). */
#define FDCAN_FILTER_RANGE 0U
#define FDCAN_FILTER_DUAL 1U
#define FDCAN_FILTER_MASK 2U
#define FDCAN_FILTER_RANGE_NOMASK 3U

/* Filter action (SFEC / EFEC codes). OFF writes a disabled element. RXBUF stores the frame in the dedicated
 * Rx buffer whose index is id2 (the type is ignored by the hardware; the driver writes RANGE). */
#define FDCAN_FILTER_OFF 0U
#define FDCAN_FILTER_FIFO0 1U
#define FDCAN_FILTER_FIFO1 2U
#define FDCAN_FILTER_REJECT 3U
#define FDCAN_FILTER_RXBUF 7U

typedef struct
{
    uint8_t type;      /* FDCAN_FILTER_RANGE .. FDCAN_FILTER_RANGE_NOMASK */
    uint8_t action;    /* FDCAN_FILTER_OFF .. FDCAN_FILTER_RXBUF */
    uint8_t reserved[2]; /* 0 */
    uint32_t id1;      /* 11 bit (standard) or 29 bit (extended) */
    uint32_t id2;
} FDCAN_Filter;

/* One frame. Rx: every field is filled, data beyond len is zero. Tx: id, xtd, rtr, fdf, brs, len, mm and
 * data are used (esi, anmf, fidx, truncated are ignored). len is in bytes: 0..8, and for FD frames also
 * 12, 16, 20, 24, 32, 48, 64. A remote frame (rtr) has no data: len is its requested length (DLC, 0..8)
 * and data stays unused. */
typedef struct
{
    uint32_t id;        /* standard: 0..0x7FF, extended: 0..0x1FFFFFFF (not shifted) */
    uint8_t xtd;        /* 1 = 29 bit identifier */
    uint8_t rtr;        /* 1 = remote frame */
    uint8_t esi;        /* Rx: error state indicator of the sender */
    uint8_t fdf;        /* 1 = CAN FD frame */
    uint8_t brs;        /* 1 = data phase at the data bit rate */
    uint8_t anmf;       /* Rx: accepted without a matching filter (non-matching frame) */
    uint8_t fidx;       /* Rx: index of the matching filter element */
    uint8_t len;        /* data bytes of the frame (Rx: the real frame length, also when truncated) */
    uint8_t truncated;  /* Rx: the frame is longer than the element data field: only the first bytes are stored */
    uint8_t mm;         /* Tx: message marker, 0..255 */
    uint8_t reserved[2];
    uint8_t data[64];
} FDCAN_Frame;

typedef struct
{
    uint8_t fill;       /* messages in the FIFO */
    uint8_t get_index;
    uint8_t put_index;
    uint8_t full;       /* RXFnS.FnF */
    uint8_t lost;       /* RXFnS.RFnL: a message was lost (cleared with FDCAN_ClearFlags in a later slice) */
    uint8_t reserved[3];
} FDCAN_RxFifoStatus;

typedef struct
{
    uint32_t pending;   /* TXBRP: transmission requested */
    uint32_t done;      /* TXBTO: transmitted */
    uint32_t cancelled; /* TXBCF: cancellation finished */
    uint8_t fifo_free;  /* TXFQS.TFFL (reads 0 in queue mode: hardware, RM) */
    uint8_t fifo_full;  /* TXFQS.TFQF */
    uint8_t get_index;  /* TXFQS.TFGI (FIFO mode) */
    uint8_t put_index;  /* TXFQS.TFQPI */
} FDCAN_TxStatus;

/* Caller duties of the receive path (CAN-19): the library keeps no per-identifier timestamps. A message that
 * does not arrive in time, and what the application does with the last received data of that identifier
 * (hold, invalidate, fall back), is decided in the caller's code from its own clock. */

/* FDCAN-9. Writes one standard / extended filter element of the plan's filter section (plan = the plan
 * the instance was initialised with). Needs CONFIG. PARAM: NULL, instance, type / action outside the
 * lists (standard: no RANGE_NOMASK), index at or above the plan's filter count, an identifier wider than
 * its format, RANGE with id1 > id2, action FIFO0 / FIFO1 on a FIFO the plan has with count 0, RXBUF with
 * id2 at or above the plan's Rx buffer count, a plan that is not valid. STATE: not CONFIG; the instance
 * registers do not hold this plan's filter section (wrong plan or instance). The extended element is
 * written F1 first, then F0, so the element is never enabled with a stale second word. */
/* Level: PARAM[F] STATE[F] */
SPL_Status FDCAN_SetStdFilter(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan, uint32_t index,
                              const FDCAN_Filter *f);
/* Level: PARAM[F] STATE[F] */
SPL_Status FDCAN_SetExtFilter(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan, uint32_t index,
                              const FDCAN_Filter *f);

/* FDCAN-10. Rx. FDCAN_TryRead takes the oldest message of Rx FIFO 0 or 1 (fifo = 0 / 1) and
 * acknowledges it (RXFnA = get index) after reading the element. WOULD_BLOCK: the FIFO is empty. PARAM:
 * NULL, fifo above 1. STATE: CCE = 1 (the message RAM state is being rebuilt); the FIFO has count 0 in
 * the plan; the registers do not hold the plan's FIFO (wrong plan). HW: fill level or get index outside
 * the plan's FIFO. A frame longer than the element data field is stored cut by the hardware: len is the
 * real frame length, truncated = 1, data holds the stored bytes and is zero beyond them (never written
 * outside the frame). FDCAN_TryReadBuffer reads dedicated Rx buffer `index` when its new-data bit
 * is set, then clears the bit (RM order: read, then clear); WOULD_BLOCK: no new data. PARAM: index at or
 * above the plan's Rx buffer count, NULL. STATE: CCE = 1; plan has no Rx buffers; RXBC does not hold the
 * plan's start. The caller serializes calls of one instance. */
/* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
SPL_Status FDCAN_TryRead(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan, uint32_t fifo,
                         FDCAN_Frame *f);
/* Level: PARAM[F] STATE[F] WOULD_BLOCK[r] */
SPL_Status FDCAN_TryReadBuffer(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan, uint32_t index,
                               FDCAN_Frame *f);
/* One RXFnS read. PARAM: NULL, fifo above 1. */
/* Level: PARAM[F] */
SPL_Status FDCAN_GetRxFifoStatus(FDCAN_GlobalTypeDef *can, uint32_t fifo, FDCAN_RxFifoStatus *st);

/* FDCAN-11. Tx. FDCAN_TryTransmit queues one frame: dedicated mode puts it into the lowest free dedicated
 * buffer, FIFO / queue mode into the put index; *slot receives the buffer number (bit mask for
 * FDCAN_GetTxStatus / FDCAN_AbortTx is 1 << slot). Element words are written first (T0, T1, data), then
 * the TXBAR request bit. No event FIFO entry is requested (EFC = 0). PARAM: NULL, identifier wider than
 * its format, len not in the list or above 8 without fdf, rtr with fdf or len above 8, brs without fdf,
 * len above the plan's Tx element data field, a flag byte above 1. STATE: INIT = 1 (stopped or bus-off),
 * CCCR.MON without the internal loopback (monitoring: nothing goes out; the internal loopback has MON = 1 and
 * does transmit), fdf with FDOE = 0, brs with BRSE = 0, the plan has no Tx buffers, TXBC does not
 * hold the plan's Tx section. BUSY: TXBAR != 0 (a request is still being taken over). WOULD_BLOCK: no
 * free buffer / FIFO full. HW: put index outside the plan's Tx buffers. Writes nothing on PARAM / STATE. */
/* Level: PARAM[F] STATE[F] HW[r] BUSY[r] WOULD_BLOCK[r] */
SPL_Status FDCAN_TryTransmit(FDCAN_GlobalTypeDef *can, const FDCAN_RamPlanEntry *plan,
                             const FDCAN_Frame *f, uint32_t *slot);
/* One read each of TXBRP, TXBTO, TXBCF and TXFQS (no read side effect). PARAM: NULL. */
/* Level: PARAM[F] */
SPL_Status FDCAN_GetTxStatus(FDCAN_GlobalTypeDef *can, FDCAN_TxStatus *st);
/* TXBCR = mask (cancellation request for the buffers in mask; cancelled ones show in TXBCF). PARAM: mask 0.
 * STATE: CCE = 1; mask names a buffer above the configured count (NDTB + TFQS). */
/* Level: PARAM[F] STATE[F] */
SPL_Status FDCAN_AbortTx(FDCAN_GlobalTypeDef *can, uint32_t mask);

/* ---- v0.6 slice C: flags, interrupts, errors, bus-off, test modes ---- */

/* Interrupt / flag bits: IR, IE and ILS share one bit layout (RM 56.5.15 .. 56.5.17). Bits 20, 21 (BEC,
 * BEU: not on this device) and 30, 31 are reserved and refused (PARAM). */
#define FDCAN_FLAG_RF0N (1U << 0U)  /* Rx FIFO 0 new message */
#define FDCAN_FLAG_RF0W (1U << 1U)  /* Rx FIFO 0 watermark reached */
#define FDCAN_FLAG_RF0F (1U << 2U)  /* Rx FIFO 0 full */
#define FDCAN_FLAG_RF0L (1U << 3U)  /* Rx FIFO 0 message lost */
#define FDCAN_FLAG_RF1N (1U << 4U)
#define FDCAN_FLAG_RF1W (1U << 5U)
#define FDCAN_FLAG_RF1F (1U << 6U)
#define FDCAN_FLAG_RF1L (1U << 7U)
#define FDCAN_FLAG_HPM (1U << 8U)   /* high priority message */
#define FDCAN_FLAG_TC (1U << 9U)    /* transmission completed (a buffer with its TXBTIE bit) */
#define FDCAN_FLAG_TCF (1U << 10U)  /* transmission cancellation finished */
#define FDCAN_FLAG_TFE (1U << 11U)  /* Tx FIFO empty */
#define FDCAN_FLAG_TEFN (1U << 12U) /* Tx event FIFO (unused: the driver requests no events) */
#define FDCAN_FLAG_TEFW (1U << 13U)
#define FDCAN_FLAG_TEFF (1U << 14U)
#define FDCAN_FLAG_TEFL (1U << 15U)
#define FDCAN_FLAG_TSW (1U << 16U)  /* timestamp wrap-around */
#define FDCAN_FLAG_MRAF (1U << 17U) /* message RAM access failure (hardware then sets CCCR.ASM) */
#define FDCAN_FLAG_TOO (1U << 18U)  /* timeout occurred */
#define FDCAN_FLAG_DRX (1U << 19U)  /* message stored to a dedicated Rx buffer */
#define FDCAN_FLAG_ELO (1U << 22U)  /* error logging overflow */
#define FDCAN_FLAG_EP (1U << 23U)   /* error passive status changed */
#define FDCAN_FLAG_EW (1U << 24U)   /* warning status changed */
#define FDCAN_FLAG_BO (1U << 25U)   /* bus-off status changed */
#define FDCAN_FLAG_WDI (1U << 26U)  /* watchdog interrupt */
#define FDCAN_FLAG_PEA (1U << 27U)  /* protocol error, arbitration phase */
#define FDCAN_FLAG_PED (1U << 28U)  /* protocol error, data phase */
#define FDCAN_FLAG_ARA (1U << 29U)  /* access to reserved address */
#define FDCAN_FLAG_ALL 0x3FCFFFFFU /* every valid bit */

/* Error status. Every register is read ONCE (RM 56.5.12 / 56.5.13: reading PSR sets LEC and DLEC to 7 and
 * clears PXE / REDL / RBRS / RESI, reading ECR clears CEL), so the values are one snapshot. */
typedef struct
{
    uint8_t tec;        /* transmit error counter 0..255 */
    uint8_t rec;        /* receive error counter 0..127 */
    uint8_t rp;         /* receive error passive */
    uint8_t cel;        /* CAN error logging 0..255 (cleared by the read) */
    uint8_t lec;        /* last error code of the arbitration phase (7 = no change since the last read) */
    uint8_t dlec;       /* last error code of the data phase */
    uint8_t act;        /* 0 synchronizing, 1 idle, 2 receiver, 3 transmitter */
    uint8_t ep;         /* error passive */
    uint8_t ew;         /* warning (counter at 96 or more) */
    uint8_t bo;         /* bus-off */
    uint8_t resi;       /* ESI of the last received FD frame */
    uint8_t rbrs;       /* BRS of the last received FD frame */
    uint8_t redl;       /* an FD frame was received since the last read */
    uint8_t pxe;        /* protocol exception event */
    uint8_t tdcv;       /* transmitter delay compensation value 0..127 */
    uint8_t restricted; /* CCCR.ASM: restricted operation (the hardware sets it after a message RAM failure) */
    uint32_t flags;     /* IR & (BO | EW | EP | PEA | PED | ARA | MRAF | WDI) */
} FDCAN_ErrorStatus;

#define FDCAN_TEST_NORMAL 0U
#define FDCAN_TEST_MONITORING 1U
#define FDCAN_TEST_INTERNAL_LOOPBACK 2U
#define FDCAN_TEST_EXTERNAL_LOOPBACK 3U

/* FDCAN-17 / FDCAN-18. FDCAN_GetFlags: one IR read (reserved bits read as 0). ClearFlags: writes exactly
 * `mask` to IR (rc_w1: only these bits clear; there is no "clear all" constant), then reads IR back
 * (METHOD 1.7); a flag the hardware sets again at once is not an error. PARAM: NULL, mask 0 or with a
 * reserved bit. */
/* Level: PARAM[F] */
SPL_Status FDCAN_GetFlags(FDCAN_GlobalTypeDef *can, uint32_t *flags);
/* Level: PARAM[F] */
SPL_Status FDCAN_ClearFlags(FDCAN_GlobalTypeDef *can, uint32_t mask);

/* FDCAN-19. Enables (enable = 1) or disables (0) the sources in `sources` and routes them to interrupt line
 * `line` (0 or 1; ILS has one bit per source with the IE bit layout; other sources keep their line).
 * Enabling needs the line enabled in ILE (STATE: EINT0 / EINT1 is 0); the driver never changes ILE (the
 * caller's NVIC and handler own the line, FDCAN1_IT0 = 19, FDCAN2_IT0 = 20, FDCAN1_IT1 = 21,
 * FDCAN2_IT1 = 22). TC also writes TXBTIE and TCF also writes TXBCIE (all buffers, 0xFFFFFFFF or 0; HW-182).
 * Write order: ILS before IE when enabling, IE before ILS when disabling; both read back (HW). The
 * read-modify-write is not safe against another writer of IE / ILS (task and ISR): the caller serializes.
 * PARAM: sources 0 or with a reserved bit, line / enable above 1. */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status FDCAN_ITConfig(FDCAN_GlobalTypeDef *can, uint32_t sources, uint32_t line, uint32_t enable);

/* FDCAN-15. See FDCAN_ErrorStatus. PARAM: NULL. */
/* Level: PARAM[F] */
SPL_Status FDCAN_GetErrorStatus(FDCAN_GlobalTypeDef *can, FDCAN_ErrorStatus *st);

/* FDCAN-16. Bus-off recovery: clears INIT only (never CCE: CCE would clear TXBRP / TXBTO / TXBCF); the
 * hardware then waits for 129 x 11 recessive bits. STATE: PSR.BO = 0 (one PSR read, with its side
 * effects). With BO = 1 and INIT = 0 (recovery already requested): OK, no write. The pending requests'
 * fate in bus-off is not specified by the RM (HW-178). */
/* Level: PARAM[F] STATE[F] */
SPL_Status FDCAN_RecoverBusOff(FDCAN_GlobalTypeDef *can);

/* FDCAN-20. Test mode: NORMAL (TEST = 0, MON = 0), MONITORING (MON = 1), INTERNAL_LOOPBACK (TEST = 1,
 * MON = 1, TEST.LBCK = 1), EXTERNAL_LOOPBACK (TEST = 1, MON = 0, LBCK = 1). Needs CONFIG. CCCR is written
 * once and read back (HW), then TEST.LBCK for the loopbacks. While MON = 1 without loopback FDCAN_TryTransmit answers STATE.
 * PARAM: mode above 3. STATE: not CONFIG. */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status FDCAN_SetTestMode(FDCAN_GlobalTypeDef *can, uint32_t mode);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_FDCAN_H */
