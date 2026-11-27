#ifndef STM32H7_SDMMC_H
#define STM32H7_SDMMC_H
/* SDMMC driver, v0.10 (Docs/v0.10_SDMMC_CONTRACT.md): SD / MMC host, command path (CPSM) and data
 * path (DPSM) with the internal DMA (IDMA, single buffer). Two instances: SDMMC1, SDMMC2 (any other
 * pointer is SPL_ERR_PARAM). RM0433 Rev 9 section 55.
 *
 * No handle, no static state, no function waits. The SD card protocol (CMD0, ACMD41, CSD, ...) is
 * not here: it lives in the card layer eSPL/SD (U-3). Out of scope: SDIO, e-MMC boot, 8-bit
 * bus, 1.8 V switch, UHS / DLYB tuning, IDMA double buffer, FIFO by software, DTEN start (RM: DTEN
 * must not start SD transfers), FIFORST (the hardware manages the FIFO in IDMA mode).
 *
 * Status codes: card and line errors (CTIMEOUT, CCRCFAIL, DTIMEOUT, DCRCFAIL, TXUNDERR, RXOVERR,
 * DABORT, IDMATE) are SPL_ERR_HW; the raw STAR image in the result structure tells which flag came.
 * The two result functions consume (clear) the flags of a terminal result themselves (D-2). PARAM
 * and the STATE answers on software bits (PWRCTRL, IDMAEN, DLENR) are SPL_REQUIRE (FULL only,
 * METHOD 1.12); the busy gate (CPSMACT, DPSMACT), the stale-flag STATE and all result answers are
 * plain returns.
 *
 * Flow (RM 55.5): SDMMC_PrepareData (DTIMER, DLENR, DCTRL, IDMA) -> SDMMC_SendCommand with trans =
 * 1 -> SDMMC_GetCommandResult -> SDMMC_GetDataResult. Multiple blocks (multi = 1, DTMODE = 11):
 * after DATAEND send CMD12 with stop = 1. A data error can leave the DPSM active (RM Table 473):
 * SDMMC_GetDataResult reports SPL_ERR_HW at once but consumes nothing until DPSMACT = 0; send CMD12
 * with stop = 1 first. A busy timeout (card holds D0 low) is recovered only by the RCC reset of the
 * instance. R1b commands: SDMMC_SetDataTimeout before the command, then SDMMC_GetCommandResult with
 * wait_busy = 1.
 *
 * Caller duties: bus clock (RCC_PERIPH_SDMMC1 / RCC_PERIPH_SDMMC2), kernel clock
 * (RCC_SetSdmmcKernelSource), GPIO alternate functions, NVIC. IDMA bypasses the D-cache: clean the
 * buffer before a write, invalidate it after a read result (32-byte aligned buffer and length), or
 * place it in a non-cacheable MPU region. Two writes to CLKCR or CMDR need 7 sdmmc_hclk periods
 * between them (RM 55.10.2 / 55.10.4): SDMMC_SendCommand reads CMDR back after the write (HW-1001).
 * Erratum ES0392 2.8.6: the end bit of a response or of a data block is not checked (no workaround,
 * no communication failure). */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* POWER.PWRCTRL codes (01 is reserved). Leaving ON needs the RCC reset of the instance (RM 55.6.7).
 */
typedef enum
{
    SDMMC_POWER_OFF = 0U,   /* SDMMC disabled, card clock stopped, lines driven high. */
    SDMMC_POWER_CYCLE = 2U, /* SDMMC disabled, card clock stopped, lines driven low. */
    SDMMC_POWER_ON = 3U     /* Card clocked; commands allowed after 74 SDMMC_CK cycles. */
} SDMMC_PowerState;

/* Bus width: 1 or 4 data lines (the 8-bit e-MMC bus is out of scope). */
typedef enum
{
    SDMMC_BUS_1BIT = 0U,
    SDMMC_BUS_4BIT = 1U
} SDMMC_BusWidth;

/* CLKCR fields written by SDMMC_Init and SDMMC_SetBusConfig. SDMMC_CK = sdmmc_ker_ck / (2 *
 * clk_div), clk_div = 0: no division. */
typedef struct
{
    uint32_t clk_div;    /* CLKDIV 0..1023. */
    uint32_t bus_width;  /* SDMMC_BusWidth. */
    uint32_t neg_edge;   /* NEGEDGE 0 / 1. */
    uint32_t power_save; /* PWRSAV 0 / 1: SDMMC_CK only while the bus is active. */
    uint32_t hw_flow;    /* HWFC_EN 0 / 1. */
} SDMMC_BusConfigTypeDef;

/* Response kind (CMDR.WAITRESP codes). */
typedef enum
{
    SDMMC_RESP_NONE = 0U,        /* No response: CMDSENT ends the command. */
    SDMMC_RESP_SHORT = 1U,       /* 48-bit response with CRC (R1, R1b, R6, R7). */
    SDMMC_RESP_SHORT_NOCRC = 2U, /* 48-bit response without CRC check (R3, R4). */
    SDMMC_RESP_LONG = 3U         /* 136-bit response (R2). */
} SDMMC_RespKind;

typedef struct
{
    uint32_t index; /* CMDINDEX 0..63. */
    uint32_t arg;   /* ARGR. */
    uint32_t resp;  /* SDMMC_RespKind. */
    uint32_t trans; /* CMDTRANS 0 / 1: the command starts the data transfer prepared by
                       SDMMC_PrepareData. */
    uint32_t stop;  /* CMDSTOP 0 / 1: stop transmission (CMD12); not together with trans. */
} SDMMC_CommandTypeDef;

typedef struct
{
    uint32_t star;    /* Raw STAR image of the decision (every result). */
    uint32_t respcmd; /* RESPCMDR (OK and SPL_ERR_HW only). */
    uint32_t resp[4]; /* RESP1R..RESP4R (OK and SPL_ERR_HW only); a short response is resp[0]. */
} SDMMC_CommandResultTypeDef;

typedef struct
{
    void *
        buf; /* Word aligned; the range must be reachable by the instance IDMA (contract note 1). */
    uint32_t length;     /* DATALENGTH 1..0x01FFFFFF bytes, a multiple of the block size. */
    uint32_t block_log2; /* DBLOCKSIZE: block = 2^block_log2 bytes, 0..14 (9: 512 bytes). */
    uint32_t dir;        /* DTDIR: 0 host to card (write), 1 card to host (read). */
    uint32_t
        multi; /* DTMODE: 0 block data transfer, 1 block transfer ended by CMD12 (DTMODE = 11). */
    uint32_t timeout; /* DTIMER in card bus clock periods. */
} SDMMC_DataTypeDef;

typedef struct
{
    uint32_t star;  /* Raw STAR image of the decision (every result). */
    uint32_t count; /* Bytes moved (DLENR - DCNTR); meaningful on SPL_OK only (RM 55.10.10). */
} SDMMC_DataResultTypeDef;

/* STAR / ICR / MASKR bits in scope (RM 55.10.11..13; same position in the three registers). */
#define SDMMC_FLAG_CCRCFAIL (1UL << 0U)
#define SDMMC_FLAG_DCRCFAIL (1UL << 1U)
#define SDMMC_FLAG_CTIMEOUT (1UL << 2U)
#define SDMMC_FLAG_DTIMEOUT (1UL << 3U)
#define SDMMC_FLAG_TXUNDERR (1UL << 4U)
#define SDMMC_FLAG_RXOVERR (1UL << 5U)
#define SDMMC_FLAG_CMDREND (1UL << 6U)
#define SDMMC_FLAG_CMDSENT (1UL << 7U)
#define SDMMC_FLAG_DATAEND (1UL << 8U)
#define SDMMC_FLAG_DBCKEND (1UL << 10U)
#define SDMMC_FLAG_DABORT (1UL << 11U)
#define SDMMC_FLAG_BUSYD0END (1UL << 21U)
#define SDMMC_FLAG_IDMATE (1UL << 27U)
/* STAR state bits (read only, not clearable). */
#define SDMMC_STATE_DPSMACT (1UL << 12U)
#define SDMMC_STATE_CPSMACT (1UL << 13U)
#define SDMMC_STATE_BUSYD0 (1UL << 20U)

#define SDMMC_CMD_FLAGS                                                                            \
    (SDMMC_FLAG_CCRCFAIL | SDMMC_FLAG_CTIMEOUT | SDMMC_FLAG_CMDREND | SDMMC_FLAG_CMDSENT |         \
     SDMMC_FLAG_BUSYD0END)
#define SDMMC_DATA_ERRORS                                                                          \
    (SDMMC_FLAG_DCRCFAIL | SDMMC_FLAG_DTIMEOUT | SDMMC_FLAG_TXUNDERR | SDMMC_FLAG_RXOVERR |        \
     SDMMC_FLAG_DABORT | SDMMC_FLAG_IDMATE)
#define SDMMC_DATA_FLAGS (SDMMC_DATA_ERRORS | SDMMC_FLAG_DATAEND | SDMMC_FLAG_DBCKEND)
#define SDMMC_ALL_FLAGS (SDMMC_CMD_FLAGS | SDMMC_DATA_FLAGS)
/* Flags with an interrupt enable in MASKR (RM 55.10.13): every flag in scope except IDMATE (MASKR
 * bit 27 is reserved; an IDMA transfer error is reported with another flag, RM 55.5.7). */
#define SDMMC_IT_FLAGS (SDMMC_ALL_FLAGS & ~SDMMC_FLAG_IDMATE)

/* S01. CLKCR = cfg (DDR = BUSSPEED = SELCLKRX = 0), MASKR = 0, ICR = SDMMC_ALL_FLAGS. POWER and
 * DTIMER are not touched. SPL_BUSY while CPSMACT or DPSMACT (RM: CLKCR is written only with both
 * idle). */
/* Level: PARAM[F] BUSY[r] */
SPL_Status SDMMC_Init(SDMMC_TypeDef *instance, const SDMMC_BusConfigTypeDef *cfg);
/* S02. POWER = state. SPL_ERR_STATE while PWRCTRL = ON: only the RCC reset of the instance leaves
 * it (RM 55.6.7). After ON wait 74 SDMMC_CK cycles before the first command (caller). */
/* Level: PARAM[F] STATE[F] */
SPL_Status SDMMC_SetPowerState(SDMMC_TypeDef *instance, SDMMC_PowerState state);
/* S03. CLKCR CLKDIV, WIDBUS, NEGEDGE, PWRSAV, HWFC_EN = cfg (read-modify-write; the other bits are
 * kept). SPL_BUSY while CPSMACT or DPSMACT. */
/* Level: PARAM[F] BUSY[r] */
SPL_Status SDMMC_SetBusConfig(SDMMC_TypeDef *instance, const SDMMC_BusConfigTypeDef *cfg);
/* S04. ARGR = arg, then one CMDR write with CPSMEN = 1, then a CMDR read-back (7 hclk rule).
 * SPL_BUSY: CPSMACT, or trans and DPSMACT. SPL_ERR_STATE: PWRCTRL != ON; trans without a prepared
 * transfer (IDMAEN = 0 or DLENR = 0); a command flag of the previous command not consumed yet
 * (SDMMC_GetCommandResult or SDMMC_ClearFlags first). */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status SDMMC_SendCommand(SDMMC_TypeDef *instance, const SDMMC_CommandTypeDef *cmd);
/* S05. Decides on one STAR image, in this order: CTIMEOUT or CCRCFAIL -> SPL_ERR_HW; resp_kind NONE
 * and CMDSENT -> SPL_OK; resp_kind != NONE and CMDREND: wait_busy = 0 -> SPL_OK; wait_busy = 1:
 * BUSYD0END -> SPL_OK, DTIMEOUT -> SPL_ERR_HW (busy timeout), BUSYD0 = 0 -> SPL_OK (the card was
 * not busy: BUSYD0END never comes), else SPL_WOULD_BLOCK; CPSMACT -> SPL_WOULD_BLOCK; otherwise
 * SPL_ERR_STATE (no command sent, or resp_kind does not match the command). On SPL_OK and
 * SPL_ERR_HW: out->respcmd and out->resp[] are read, then ICR = SDMMC_CMD_FLAGS (| DTIMEOUT on a
 * busy timeout). out->star is written on every result except SPL_ERR_PARAM. wait_busy = 1 only with
 * SDMMC_RESP_SHORT (R1b). */
/* Level: PARAM[F] STATE[r] HW[r] WOULD_BLOCK[r] */
SPL_Status SDMMC_GetCommandResult(SDMMC_TypeDef *instance, SDMMC_RespKind resp_kind,
                                  uint32_t wait_busy, SDMMC_CommandResultTypeDef *out);
/* S06. DTIMER = timeout, DLENR = length, DCTRL = DTDIR | DTMODE | DBLOCKSIZE (DTEN = 0), IDMABASE0R
 * = buf, IDMACTRLR = IDMAEN last. The transfer starts with the next SDMMC_SendCommand with trans
 * = 1. SPL_BUSY: CPSMACT or DPSMACT. SPL_ERR_STATE: PWRCTRL != ON; IDMAEN = 1 (previous transfer
 * not finished: SDMMC_GetDataResult or SDMMC_CancelData); a data flag not consumed. */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status SDMMC_PrepareData(SDMMC_TypeDef *instance, const SDMMC_DataTypeDef *xfer);
/* S07. Decides on one STAR image, in this order: IDMATE -> SPL_ERR_HW (with DATAEND on a read:
 * reset the instance, ES0392 2.8.3); DCRCFAIL, DTIMEOUT, TXUNDERR, RXOVERR, DABORT -> SPL_ERR_HW;
 * DATAEND -> SPL_OK; IDMAEN = 1 -> SPL_WOULD_BLOCK; otherwise SPL_ERR_STATE (nothing prepared).
 * SPL_OK and SPL_ERR_HW consume only when DPSMACT = 0: res->count, ICR = SDMMC_DATA_FLAGS,
 * IDMACTRLR = 0. SPL_ERR_HW with DPSMACT = 1 writes nothing (send CMD12 with stop = 1, then call
 * again); SPL_OK with DPSMACT = 1 is reported as SPL_WOULD_BLOCK. res->star is written on every
 * result except SPL_ERR_PARAM. */
/* Level: PARAM[F] STATE[r] HW[r] WOULD_BLOCK[r] */
SPL_Status SDMMC_GetDataResult(SDMMC_TypeDef *instance, SDMMC_DataResultTypeDef *res);
/* S08. *star = STAR (raw, no side effects). */
/* Level: PARAM[F] */
SPL_Status SDMMC_GetStatus(SDMMC_TypeDef *instance, uint32_t *star);
/* S09. ICR = flags (write 1 to clear), then a STAR read-back. flags: non-zero, only SDMMC_ALL_FLAGS
 * bits. */
/* Level: PARAM[F] */
SPL_Status SDMMC_ClearFlags(SDMMC_TypeDef *instance, uint32_t flags);
/* S10. MASKR |= mask (enable = 1) or MASKR &= ~mask (enable = 0). mask: non-zero, only
 * SDMMC_IT_FLAGS (IDMATE has no
 * interrupt enable) bits. */
/* Level: PARAM[F] */
SPL_Status SDMMC_InterruptConfig(SDMMC_TypeDef *instance, uint32_t mask, uint32_t enable);
/* S11. IDMACTRLR = 0 and ICR = SDMMC_DATA_FLAGS: drops a prepared transfer that did not start or
 * whose command failed. SPL_BUSY while DPSMACT (send CMD12 first). No write when IDMAEN = 0 and no
 * data flag is set. */
/* Level: PARAM[F] BUSY[r] */
SPL_Status SDMMC_CancelData(SDMMC_TypeDef *instance);
/* S12. Pure: *div = the smallest CLKDIV with sdmmc_ker_ck / (2 * CLKDIV) <= max_ck_hz (0 when
 * ker_hz <= max_ck_hz: no division), *ck_hz = the resulting SDMMC_CK (rounded down). SPL_ERR_PARAM:
 * NULL, zero input, or max_ck_hz below ker_hz / 2046. Card identification uses max_ck_hz = 400000
 * (SD specification: at most 400 kHz). */
/* Level: PARAM[F] */
SPL_Status SDMMC_CalcClockDiv(uint32_t ker_hz, uint32_t max_ck_hz, uint32_t *div, uint32_t *ck_hz);
/* S13. DTIMER = timeout (card bus clock periods): the data timeout and the R1b busy timeout
 * (RM 55.6.6: write it before an R1b command). SPL_BUSY while CPSMACT or DPSMACT. */
/* Level: PARAM[F] BUSY[r] */
SPL_Status SDMMC_SetDataTimeout(SDMMC_TypeDef *instance, uint32_t timeout);

#ifdef __cplusplus
}
#endif
#endif /* STM32H7_SDMMC_H */
