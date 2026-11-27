#ifndef STM32H7_I2C_H
#define STM32H7_I2C_H
/* I2C driver, controller (master) mode, I2C1..I2C4 (RM0433 Rev 9 section 47;
 * Docs/v0.4_I2C_CONTRACT.md, I2C-1..19).
 *
 * Port source (METHOD section 8): the H7 I2C is the same v2 IP as the G4 one (TIMINGR, CR2 NBYTES /
 * RELOAD / AUTOEND, ISR / ICR, TXDR / RXDR); the transfer logic comes from eSPL G4
 * (Src/stm32g4_i2c.c, Docs/v0.10_I2C_CONTRACT.md). The H7 differences are in the contract ("G4'ten
 * fark"): four instances (I2C4 in D3, BDMA served), SMBus / timeout hardware on every instance, OVR
 * is a target mode flag only, the first byte of a write is loaded before START (ERRATA
 * ES0392 2.19.9). Instances: IS_I2C_ALL_INSTANCE (I2C1..I2C4); any other pointer -> SPL_ERR_PARAM.
 *
 * Scope: controller mode, polling / TryRead / TryWrite and interrupt or DMA request bits, 7 and 10
 * bit addresses, transfers up to 0xFFFFFFFF bytes (RELOAD chunks), timeout detection. Target mode,
 * own addresses, general call, SMBus / PMBus (PEC, ALERT, host / device default addresses), wake-up
 * from Stop and the target side errata (ES0392 2.19.6 / 2.19.7 / 2.19.8 / 2.19.10) are out of scope
 * (SCOPE).
 *
 * Caller duties: bus clock (RCC_EnablePeriphClock), kernel clock selector and frequency (no RCC
 * selector API for I2C yet, contract K-1) and TIMINGR (computed by the caller, for example with
 * STM32CubeMX; the driver has no timing calculator), GPIO open-drain alternate function with
 * pull-ups, FM+ drive bits in SYSCFG, NVIC, DMA stream / DMAMUX (I2C4: BDMA), bus recovery of a
 * held SDA line (board layer), before Stop mode: PE = 0 (ERRATA ES0392 2.19.2). ERRATA
 * ES0392 2.19.3: the I2C kernel clock must be at least 4 MHz (Sm), 10 MHz (Fm), 20 MHz (Fm+) for a
 * transmitter with the minimum standard setup time (caller's RCC choice). ERRATA ES0392 2.19.9: the
 * first byte of a write phase is loaded with I2C_WriteFirstByte before I2C_StartTransfer /
 * I2C_RestartTransfer (rejected otherwise); with DMA the first byte also comes from the CPU and the
 * DMA moves length - 1 bytes. ERRATA ES0392 2.19.4: a controller mode BERR may be spurious and the
 * transfer continues; the byte services, the poll functions and the reload / restart calls do not
 * stop on BERR alone, a fresh START returns SPL_ERR_HW while BERR = 1; BERR is cleared explicitly
 * with I2C_ClearFlags. Error flags are never cleared silently. 32-bit register accesses only.
 * Also the caller's: the bus is idle before a START (RM0433 47.4.9: bus idle detection or the GPIO
 * IDR bits of SDA / SCL; a stuck peripheral is cured by I2C_Abort + I2C_Enable); the kernel clock
 * selector is shared (I2C1 / I2C2 / I2C3 use I2C123SEL: do not change it while one of them runs);
 * the SMBus timeout counter may keep running while the core is halted (DBGMCU freeze bits);
 * I2C4 requests go through BDMA / DMAMUX2 (their errata and DMA rules are in the BDMA contract).
 * Error recovery by error kind is written in the contract ("Hata kurtarma"): NACKF and TIMEOUT end
 * with an automatic STOP (no I2C_Stop; STOPF is seen with I2C_GetFlags), ARLO releases the bus
 * (no STOP, wait for BUSY = 0 or I2C_Abort); I2C_ClearFlags of the ending flag empties TXDR / RXDR.
 */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* I2C_InitTypeDef: timingr = TIMINGR image (non zero, reserved bits 27:24 clear), digital_filter =
 * DNF 0..15 (filters spikes up to DNF * kernel clock periods), analog_filter_off = ANFOFF (1 =
 * analog noise filter off), reserved must be zero. */
typedef struct
{
    uint32_t timingr;
    uint8_t digital_filter;
    uint8_t analog_filter_off;
    uint8_t reserved[2];
} I2C_InitTypeDef;

/* Transfer options (I2C_StartTransfer / I2C_RestartTransfer). */
#define I2C_XFER_READ 0x01U    /* RD_WRN = 1 (controller receiver) */
#define I2C_XFER_AUTOEND 0x02U /* STOP after the last chunk; else TC (software end) */
#define I2C_XFER_ADDR10 0x04U  /* ADD10 = 1, the address is 10 bit */
#define I2C_XFER_HEAD10R                                                                           \
    0x08U /* 10 bit read header only (after a write to the same target); restart only */

/* Caller owned transfer bookkeeping. The driver has no hidden state: one object per active
 * transfer, owned and serialized by the caller. */
typedef struct
{
    uint32_t remaining; /* bytes not yet programmed into NBYTES */
    uint32_t autoend;   /* 1: STOP after the last chunk; 0: software end (TC) */
} I2C_TransferTypeDef;

/* I2C-1. PE = 0 only. Writes CR1 (filters only: every interrupt enable, DMA bit, target / SMBus bit
 * 0), CR2 (0), OAR1 (0), OAR2 (0), TIMEOUTR (0), TIMINGR in this order; ISR / ICR / PECR untouched.
 * A previous target, SMBus or timeout configuration is removed (those are out of scope). */
/* Caller: bus clock, kernel clock >= ERRATA ES0392 2.19.3 minimum, TIMINGR for that clock, GPIO AF.
 */
/* Level: PARAM[F] STATE[F] */
SPL_Status I2C_Init(I2C_TypeDef *instance, const I2C_InitTypeDef *cfg);
/* I2C-2. PE already 1 -> OK, no write. STATE: TIMINGR = 0 (I2C_Init not called). */
/* Level: PARAM[F] STATE[F] */
SPL_Status I2C_Enable(I2C_TypeDef *instance);
/* I2C-3. PE already 0 -> OK. BUSY: ISR.BUSY = 1 or CR2.START = 1 (a transfer is in flight or a
 * START is waiting for the bus: let it finish (AUTOEND: I2C_PollStop; software end: I2C_Stop after
 * TC), wait for the other controller after ARLO, or I2C_Abort). ERR_HW: an error flag is set (PE =
 * 0 would reset it: capture with I2C_GetFlags and clear first), or PE did not read back 0 (RM0433
 * 47.4.6 step 2). DMA request bits and interrupt enables are kept. */
/* Caller: stop the DMA stream first. */
/* Level: PARAM[F] HW[r] BUSY[r] */
SPL_Status I2C_Disable(I2C_TypeDef *instance);
/* I2C-4. PE = 0 at once (RM0433 47.4.6 step 1) and PE is read back (step 2): ERR_HW if it did not
 * read 0. A transfer in flight is cut (deliberate), SCL / SDA are released, flags and CR2 commands
 * are reset by hardware. Step 3 is I2C_Enable, after at least three APB clocks (the read back
 * covers it). */
/* Caller: stop the DMA stream first; a target holding SDA low needs the board layer bus recovery.
 */
/* Level: PARAM[F] HW[r] */
SPL_Status I2C_Abort(I2C_TypeDef *instance);

/* I2C-5. ERRATA ES0392 2.19.9: loads the first byte of a write phase into TXDR before the START.
 * STATE: PE = 0, START = 1 (the byte would be loaded after the START, the erratum case), TXE = 0
 * (TXDR still loaded: flush it with a PE cycle or I2C_ClearFlags of a transfer ending error), TXIS
 * = 1 (a transfer asks for data: use I2C_TryWrite). ERR_HW: NACKF / ARLO / OVR / PECERR / TIMEOUT
 * is set (I2C_ClearFlags flushes TXDR, the byte would be lost); it is reported before the TXE
 * rule, because after an address NACK the loaded byte stays in TXDR (TXE = 0 with NACKF = 1 is a
 * bus event, ERR_HW at every level). BERR alone does not stop the load (2.19.4, it does not
 * flush); a stale BERR is seen by I2C_StartTransfer. */
/* Caller: ClearFlags before WriteFirstByte; for a restart phase wait for TC first. If
 * I2C_StartTransfer answers BUSY, retry only the START: the byte is already loaded (after
 * I2C_Abort it is gone and must be loaded again). */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status I2C_WriteFirstByte(I2C_TypeDef *instance, uint8_t byte);
/* I2C-6. Fresh START of 1..0xFFFFFFFF bytes: chunks of up to 255 bytes, RELOAD on every chunk but
 * the last, AUTOEND only on the last chunk. address: 0..127 (7 bit; reserved addresses are not
 * refused, 0 is the general call address) or 0..1023 with I2C_XFER_ADDR10. STATE: PE = 0, TC or TCR
 * set (the bus is held by the previous transfer: I2C_Stop, I2C_RestartTransfer or I2C_ReloadService
 * first), write phase without a loaded first byte (ERRATA ES0392 2.19.9), read phase with RXNE = 1
 * (a byte of the previous read was never taken: it would be returned first; checked after ERR_HW,
 * a failed read reports ERR_HW and I2C_ClearFlags of its ending flag empties RXDR). UNSUPPORTED /
 * ERR_HW from DBGMCU_CheckRevision for a 10 bit address (ERRATA ES0392 2.19.1) or a read of more
 * than 255 bytes (2.19.5). ERR_HW: any error flag set (BERR included, 2.19.4), checked before the
 * STATE sequence rules so FULL and FAST report the same bus state alike (code review D-1). BUSY:
 * ISR.BUSY = 1 or START still pending (a stuck bus keeps a START pending with BUSY = 0: bound the
 * retries, then I2C_Abort). Clears a stale STOPF. 10 bit address: if the target does not
 * acknowledge the first address byte the controller resends the address in a loop (RM0433 47.4.9;
 * ADDRCF is not offered): no flag is raised and the transfer never ends, so bound every poll of an
 * ADDR10 transfer and leave with I2C_Abort + I2C_Enable (ES0392 2.19.1 and the RM differ here:
 * contract, HW-032). */
/* Caller: bound of the retry loop; one transfer object per active transfer. */
/* Level: PARAM[F] STATE[F] HW[r] BUSY[r] */
SPL_Status I2C_StartTransfer(I2C_TypeDef *instance, I2C_TransferTypeDef *xfer, uint16_t address,
                             uint32_t options, uint32_t length);
/* I2C-7. Repeated START after TC (software end), same chunking and rules as I2C_StartTransfer;
 * I2C_XFER_HEAD10R is accepted here only, with ADDR10 and READ. WOULD_BLOCK while TC = 0 (or START
 * pending); STATE (a result at every level, code review D-2) when TC can never set (BUSY = 0, STOPF
 * = 1 or TCR = 1), when a read phase starts with RXNE = 1 (the last byte of the previous read was
 * not taken). ERR_HW on NACKF / ARLO / OVR / PECERR / TIMEOUT (BERR alone does not abort, 2.19.4).
 */
/* Level: PARAM[F] STATE[F,r] HW[r] WOULD_BLOCK[r] */
SPL_Status I2C_RestartTransfer(I2C_TypeDef *instance, I2C_TransferTypeDef *xfer, uint16_t address,
                               uint32_t options, uint32_t length);
/* I2C-8. Call when TCR may be set: programs the next chunk (RELOAD cleared and AUTOEND applied on
 * the last one), decrements remaining. WOULD_BLOCK while TCR = 0; STATE when nothing remains or the
 * bookkeeping does not match CR2.RELOAD; ERR_HW on NACKF / ARLO / OVR / PECERR / TIMEOUT. */
/* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
SPL_Status I2C_ReloadService(I2C_TypeDef *instance, I2C_TransferTypeDef *xfer);

/* I2C-9 / 10. One byte, non-blocking. STATE: PE = 0. ERR_HW: NACKF / ARLO / OVR / PECERR / TIMEOUT
 * (BERR alone does not abort, 2.19.4), TXDR / RXDR not accessed. WOULD_BLOCK: TXIS = 0 / RXNE = 0.
 * TryRead reads RXDR (pops RXNE); *byte is written last. Success is a register transfer, not the
 * byte on the line. */
/* Caller: bound of the polling loop; serialize access to an instance. */
/* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
SPL_Status I2C_TryWrite(I2C_TypeDef *instance, uint8_t byte);
/* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
SPL_Status I2C_TryRead(I2C_TypeDef *instance, uint8_t *byte);
/* I2C-11. OK: TC = 1 (software end transfer complete, the controller holds SCL low). BUSY: not yet.
 * ERR_HW: NACKF / ARLO / OVR / PECERR / TIMEOUT (flags kept). STATE: PE = 0. */
/* Level: PARAM[F] STATE[F] HW[r] BUSY[r] */
SPL_Status I2C_PollTransferComplete(const I2C_TypeDef *instance);
/* I2C-12. OK: STOPF = 1 (the STOP of this controller was detected). BUSY: not yet. ERR_HW: NACKF /
 * ARLO / OVR / PECERR / TIMEOUT (a target NACK ends with STOPF too, with or without AUTOEND: the
 * STOP is automatic; ERR_HW stays while NACKF is set, so STOPF is read with I2C_GetFlags and both
 * flags are cleared with I2C_ClearFlags; flags kept). STATE: PE = 0. */
/* Level: PARAM[F] STATE[F] HW[r] BUSY[r] */
SPL_Status I2C_PollStop(const I2C_TypeDef *instance);
/* I2C-13. STOP after the current byte (software end: after TC; also cuts an AUTOEND-less transfer).
 * STATE: PE = 0 (validation); BUSY = 0 (nothing to stop; a bus state, reported at every level:
 * a NACK or a timeout ends the transfer with an automatic STOP, an arbitration loss releases the
 * bus, so after those errors do not call I2C_Stop). Writes CR2 without copying read-back command
 * bits. */
/* Level: PARAM[F] STATE[F,r] */
SPL_Status I2C_Stop(I2C_TypeDef *instance);

/* I2C-14 / 15 flag bits (ISR positions; ICR has its clear bit at the same position). I2C_FLAGS_ALL:
 * every ISR flag (ADDCODE / DIR are not flags). I2C_CLEAR_ALL: flags I2C_ClearFlags accepts (ADDR
 * is target mode and also clears CR2.START, ALERT is SMBus: not offered). */
#define I2C_FLAG_TXE I2C_ISR_TXE
#define I2C_FLAG_TXIS I2C_ISR_TXIS
#define I2C_FLAG_RXNE I2C_ISR_RXNE
#define I2C_FLAG_ADDR I2C_ISR_ADDR
#define I2C_FLAG_NACKF I2C_ISR_NACKF
#define I2C_FLAG_STOPF I2C_ISR_STOPF
#define I2C_FLAG_TC I2C_ISR_TC
#define I2C_FLAG_TCR I2C_ISR_TCR
#define I2C_FLAG_BERR I2C_ISR_BERR
#define I2C_FLAG_ARLO I2C_ISR_ARLO
#define I2C_FLAG_OVR I2C_ISR_OVR
#define I2C_FLAG_PECERR I2C_ISR_PECERR
#define I2C_FLAG_TIMEOUT I2C_ISR_TIMEOUT
#define I2C_FLAG_ALERT I2C_ISR_ALERT
#define I2C_FLAG_BUSY I2C_ISR_BUSY
#define I2C_FLAGS_ALL 0xBFFFU
#define I2C_ERRORS_ALL                                                                             \
    (I2C_FLAG_NACKF | I2C_FLAG_BERR | I2C_FLAG_ARLO | I2C_FLAG_OVR | I2C_FLAG_PECERR |             \
     I2C_FLAG_TIMEOUT)
#define I2C_CLEAR_ALL (I2C_FLAG_STOPF | I2C_ERRORS_ALL)
/* Level: PARAM[F] */
SPL_Status I2C_GetFlags(const I2C_TypeDef *instance, uint32_t *flags);
/* ICR = flags, then ISR is read back. Clear only what was captured. A transfer ending flag (NACKF,
 * ARLO, TIMEOUT) also flushes TXDR (ISR.TXE = 1, RM0433 47.9.7): a byte loaded for the failed
 * transfer is not sent first by the next one (CCL-2 I2C-02c); with RXNE = 1 the same flags also
 * read RXDR once first (a byte left by the failed read is not returned by the next TryRead; RXNE
 * only clears by the RXDR read). BERR does not flush (2.19.4: the transfer continues). */
/* Level: PARAM[F] */
SPL_Status I2C_ClearFlags(I2C_TypeDef *instance, uint32_t flags);

/* I2C-16 interrupt sources (CR1 bit positions). ADDRIE is target mode (not offered).
 * Read-modify-write of CR1: one writer per instance. */
#define I2C_IT_TX I2C_CR1_TXIE
#define I2C_IT_RX I2C_CR1_RXIE
#define I2C_IT_NACK I2C_CR1_NACKIE
#define I2C_IT_STOP I2C_CR1_STOPIE
#define I2C_IT_TC I2C_CR1_TCIE /* TC and TCR */
#define I2C_IT_ERR I2C_CR1_ERRIE
#define I2C_IT_ALL 0x00F6U
/* Level: PARAM[F] */
SPL_Status I2C_ITConfig(I2C_TypeDef *instance, uint32_t it_mask, uint8_t enable);
/* I2C-17 / 18. DMA request bits, one per call (CR1 TXDMAEN / RXDMAEN; the other direction is kept).
 * With DMA the first byte of a write still comes from I2C_WriteFirstByte (2.19.9). I2C4 requests
 * are served by BDMA (DMAMUX2). */
/* Level: PARAM[F] */
SPL_Status I2C_DmaTxConfig(I2C_TypeDef *instance, uint8_t enable);
/* Level: PARAM[F] */
SPL_Status I2C_DmaRxConfig(I2C_TypeDef *instance, uint8_t enable);
/* I2C-19. Writes TIMEOUTR (TIMEOUTA, TIMOUTEN, TIMEOUTB, TEXTEN); reserved bits must be zero and
 * TIDLE must be 0 (decision 2026-11-18). The enables are cleared before the fields are written, as
 * the RM requires. TIDLE = 0 detects SCL held low: the controller sends a STOP, clears START and
 * sets ISR.TIMEOUT (ERR_HW from the services). TIDLE = 1 (bus idle detection) is refused with
 * SPL_ERR_PARAM: it sets TIMEOUT when SDA and SCL stay high, that is on an IDLE bus too, and what
 * the controller does there is not described (contract, HW-033). With SPL_CHECK_LEVEL = FAST the
 * check is not compiled in: the caller must not pass TIDLE = 1. TEXTEN (tLOW:MEXT) ends in the same
 * ERR_HW / flush chain as TIDLE = 0 (the clear flushes TXDR). The SMBus timeout counter may run
 * while the core is halted (RM0433 47.8, DBGMCU freeze bits). BUSY while ISR.BUSY = 1. */
/* Level: PARAM[F] BUSY[r] */
SPL_Status I2C_TimeoutConfig(I2C_TypeDef *instance, uint32_t timeoutr);

#ifdef __cplusplus
}
#endif
#endif /* STM32H7_I2C_H */
