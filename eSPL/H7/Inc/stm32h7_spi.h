#ifndef STM32H7_SPI_H
#define STM32H7_SPI_H
/* SPI driver, SPI mode, SPI1..SPI6 (RM0433 Rev 9 section 50; Docs/v0.4_SPI_CONTRACT.md, SPI-1..17).
 *
 * Port source (METHOD section 8): the H7 SPI is a different IP than the G4 one (FIFO, TSIZE,
 * CSTART, EOT, CFG1/CFG2); only naming and the test method come from eSPL G4
 * (Docs/v0.11_SPI_CONTRACT.md). Instances: IS_SPI_ALL_INSTANCE (SPI1..SPI6); any other pointer ->
 * SPL_ERR_PARAM. SPI1..3: 32 bit frames, 16 byte FIFO; SPI4..6: 16 bit frames, 8 byte FIFO. I2S, TI
 * mode, TSER extension, IOLOCK and low power operation are out of scope (SCOPE).
 *
 * Caller duties: bus clock (RCC_EnablePeriphClock), kernel clock selector and frequency (no RCC
 * selector API for SPI yet, contract K-1), GPIO alternate function and SCK idle pull, NVIC, DMA
 * stream / DMAMUX / cache maintenance, chip select of multi device buses, SCK rate within the
 * device limit.
 * ERRATA ES0392 2.22.2 / 2.22.6: the driver keeps no time. After EOT wait at least one SCK period
 * (SPI_CalcSckPeriodCycles) before SPI_Disable, and before SPI_MasterStart unless the SPI was
 * disabled and enabled again. Start every transaction with SPI_Disable -> SPI_Enable.
 * SPI_Disable of a slave with the transmitter open answers SPL_BUSY while TXC = 0 (TxFIFO data or
 * a frame in flight; the slave cannot know the master's frame length): wait for TXC or cut the
 * frame with SPI_Abort (CCL-2 SPI-07). SPI_DmaTxConfig / SPI_DmaRxConfig with SPE = 1 write CFG1
 * back (RM0433 50.11.3: the request bits are writable); bits that do not change keep their value
 * (CCL-2 SPI-03a).
 * Error flags are never cleared silently: TryRead returns SPL_ERR_HW without reading RXDR; clear
 * with SPI_ClearFlags. SR reads have no side effect. 32-bit register accesses only, except the
 * data registers whose access width follows the frame size (MISRA deviation D-06).
 * Recovery (contract "Hata kurtarma"): MODF: SPI_Abort first (the MODF handler must disable TXPIE /
 * EOTIE, the hardware forced SPE = 0), then ClearFlags(MODF), NSS inactive, Init, Enable. OVR:
 * capture with GetFlags, stop the traffic, ClearFlags(OVR), drain with TryRead, then Disable
 * (Disable does not drain). Master receiver stop: MasterSuspend, SUSP = 1, read the RxFIFO empty,
 * ClearFlags(SUSP), Disable. CRC registers: read before SPI_Disable (their content after SPE = 0 is
 * not defined). */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* SPI_InitTypeDef.mode (CFG2.MASTER) */
#define SPI_MODE_SLAVE 0U
#define SPI_MODE_MASTER 1U
/* SPI_InitTypeDef.comm (CFG2.COMM) */
#define SPI_COMM_FULL_DUPLEX 0U
#define SPI_COMM_SIMPLEX_TX 1U
#define SPI_COMM_SIMPLEX_RX 2U
#define SPI_COMM_HALF_DUPLEX 3U /* direction: SPI_OPT_HDDIR_TX (set = transmitter) */
/* SPI_InitTypeDef.prescaler (CFG1.MBR): SCK = kernel clock / (2 << code), master only. */
#define SPI_PRESC_DIV2 0U
#define SPI_PRESC_DIV4 1U
#define SPI_PRESC_DIV8 2U
#define SPI_PRESC_DIV16 3U
#define SPI_PRESC_DIV32 4U
#define SPI_PRESC_DIV64 5U
#define SPI_PRESC_DIV128 6U
#define SPI_PRESC_DIV256 7U
/* SPI_InitTypeDef.nss */
#define SPI_NSS_SOFT 0U    /* SSM = 1; SSI set by the driver (master inactive, slave selected) */
#define SPI_NSS_HARD_IN 1U /* SSM = 0, SSOE = 0: slave select input / multimaster */
#define SPI_NSS_HARD_OUT                                                                           \
    2U /* SSM = 0, SSOE = 1: master drives NSS (needs TSIZE > 0), master only */
/* SPI_InitTypeDef.udr_detect (CFG1.UDRDET) / udr_config (CFG1.UDRCFG), slave only. */
#define SPI_UDR_DETECT_FRAME_BEGIN 0U
#define SPI_UDR_DETECT_FRAME_END 1U
#define SPI_UDR_DETECT_NSS 2U
#define SPI_UDR_CONFIG_PATTERN 0U /* send udr_pattern */
#define SPI_UDR_CONFIG_LAST_RX 1U /* repeat the last received frame */
#define SPI_UDR_CONFIG_LAST_TX 2U /* repeat the last transmitted frame */
/* SPI_InitTypeDef.options (bit mask) */
#define SPI_OPT_CPOL 0x0001U
#define SPI_OPT_CPHA 0x0002U
#define SPI_OPT_LSBFIRST 0x0004U
#define SPI_OPT_NSS_ACTIVE_HIGH 0x0008U /* SSIOP */
#define SPI_OPT_IOSWP 0x0010U           /* swap MISO / MOSI */
#define SPI_OPT_HDDIR_TX 0x0020U        /* half duplex transmitter (HDDIR) */
#define SPI_OPT_MASRX 0x0040U           /* master automatic suspend, master only */
#define SPI_OPT_SSOM 0x0080U            /* NSS pulses between frames: NSS_HARD_OUT and midi >= 2 */
#define SPI_OPT_AFCNTR 0x0100U          /* keep the pins while disabled, master only */
#define SPI_OPT_CRC_FULL 0x0200U  /* CRC33_17: full size polynomial (implied for max frame size) */
#define SPI_OPT_TCRC_ONES 0x0400U /* TCRCINI */
#define SPI_OPT_RCRC_ONES 0x0800U /* RCRCINI */
#define SPI_OPT_ALL 0x0FFFU

/* data_bits 4..32 (SPI4..6: 16), fifo_threshold 1..16 frames (2 packets must fit the FIFO),
 * crc_size 0 (CRC off) or 4..max bits and a multiple of data_bits, crc_poly: register value
 * (CRC33_17 = 1: low bits of the polynomial), udr_pattern: slave underrun frame. */
typedef struct
{
    uint32_t crc_poly;
    uint32_t udr_pattern;
    uint32_t options;
    uint16_t crc_size;
    uint8_t mode;
    uint8_t comm;
    uint8_t data_bits;
    uint8_t prescaler;
    uint8_t fifo_threshold;
    uint8_t nss;
    uint8_t midi;
    uint8_t mssi;
    uint8_t udr_detect;
    uint8_t udr_config;
} SPI_InitTypeDef;

/* SPI-1. SPE = 0 only. Writes IER (0), CR2 (0), CRCPOLY (CRC only), UDRDR (slave only), CR1, CFG1
 * (DMA bits 0), CFG2 in this order; I2SCFGR / SR / IFCR untouched.
 * ERRATA ES0392 2.22.3: slave + CRC + udr_detect != 0 -> PARAM. ERRATA ES0392 2.22.5: CRCSIZE is
 * written 00111 when the CRC is off. PARAM also: data_bits 17..24 with fifo_threshold > 1
 * (provisional, onay bekliyor: a single 17..24 bit frame is invisible to RXWNE / RXPLVL and RXP
 * stays 0 while FTHLV > 0, so SPI_Disable could not see an unread frame; code review O-4), crc_poly
 * > 0xFFFF on SPI4..6 (CRCPOLY[31:16] is reserved there), mssi != 0 without nss = SPI_NSS_HARD_OUT,
 * slave with (udr_detect = 00 and udr_config = 10) or (udr_detect = 10 and SPI_NSS_SOFT)
 * (RM0433 50.5.2 "must avoid"). STATE: SPE, CR1.IOLOCK, SPI1..3 I2SCFGR.I2SMOD = 1 (I2SCFGR is
 * never written). MODF = 1 -> ERR_HW (SPI_Abort, ClearFlags(MODF), NSS inactive, then Init again).
 * Master with software NSS: the last store is IFCR = MODFC (HW-042: MODF is evaluated with SPE = 0,
 * so the CR1 / CFG2 window can leave a MODF that no NSS caused).
 */
/* Caller: clock, GPIO AF, SCK limit of the device (SPI_Disable -> SPI_Init -> SPI_Enable when the
 * device changes), NSS level at start. */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status SPI_Init(SPI_TypeDef *instance, const SPI_InitTypeDef *cfg);
/* SPI-2. SPE already 1 -> OK, no write. MODF = 1 -> ERR_HW. ERRATA ES0392 2.22.5: CRCEN = 0 with
 * TSIZE > 0 and CRCSIZE < 00111 -> STATE. CRCEN = 1 with TSIZE = 0 -> STATE (an endless transaction
 * has no CRC block end, RM0433 50.5.3: SPI_SetTransferSize first). */
/* Caller: slave TXDR filled before the master clocks; DMA request bits set before (SPI-15/16). */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status SPI_Enable(SPI_TypeDef *instance);
/* SPI-3. SPE already 0 -> OK. BUSY: master CSTART = 1 and (TSIZE > 0, or TSIZE = 0 transmitting
 * with TXC = 0) and SUSP = 0. STATE: master CSTART = 1 with SUSP = 1 (MASRX automatic suspend: the
 * hardware waits for software, so never BUSY; code review O-1), master CSTART = 1 receiving
 * endlessly (also the window after SPI_MasterSuspend before SUSP = 1 shows: wait for SUSP = 1;
 * every level, O-2), SUSP = 1, RxFIFO not empty (SUSP and unread data are hardware events: STATE at
 * every level, also with OVR set). ERR_HW: OVR / UDR / CRCE set with an empty RxFIFO (capture and
 * clear first). ERRATA ES0392 2.22.4: TXPIE and EOTIE are cleared before SPE. ERRATA ES0392 2.22.6:
 * no delay is inserted. DMA request bits are kept. */
/* Caller: wait >= one SCK period after EOT (SPI_CalcSckPeriodCycles); stop the DMA streams first;
 * read the RxFIFO empty; slave: decide the end of the transaction (NSS / frame count). */
/* Level: PARAM[F] STATE[r] HW[r] BUSY[r] */
SPL_Status SPI_Disable(SPI_TypeDef *instance);
/* SPI-4. Clears TXPIE / EOTIE, then SPE = 0 at once: frame cut, FIFOs and OVR / UDR / CRCE reset
 * by hardware (deliberate). */
/* Caller: stop the DMA streams first. */
/* Level: PARAM[F] */
SPL_Status SPI_Abort(SPI_TypeDef *instance);
/* SPI-5. SPE = 0 only. CR2 = tsize (TSER 0); 0 = endless transaction. tsize 0xFFFF or 0 with the
 * CRC on -> PARAM (no CRC in an endless transaction). ERRATA ES0392 2.22.4: tsize 0 with EOTIE set
 * -> STATE. */
/* Level: PARAM[F] STATE[F] */
SPL_Status SPI_SetTransferSize(SPI_TypeDef *instance, uint32_t tsize);
/* SPI-6. Master, SPE = 1. SUSP = 1 -> STATE at every level, also with CSTART = 1 (MASRX automatic
 * suspend: not running; code review O-3). CSTART already 1 (SUSP = 0) -> OK, no write. STATE: EOT
 * still set (clear it), NSS output with TSIZE = 0. MODF = 1 -> ERR_HW. ERRATA ES0392 2.22.2: see
 * the file header.
 */
/* Caller: >= one SCK period after EOT unless disabled and enabled again; TXFIFO data. */
/* Level: PARAM[F] STATE[F,r] HW[r] */
SPL_Status SPI_MasterStart(SPI_TypeDef *instance);
/* SPI-7. CSUSP: the master completes the frame, SUSP = 1, CSTART is cleared. Then
 * SPI_ClearFlags(SUSP), read the RxFIFO, SPI_Disable; restart only after Disable -> Enable. */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status SPI_MasterSuspend(SPI_TypeDef *instance);

/* SPI-8 / 9. One frame, non-blocking. Access width follows data_bits (8 / 16 / 32 bit). STATE: SPE
 * = 0, direction closed by comm / HDDIR, FIFO threshold != 1, TXTF = 1 (TryWrite). WOULD_BLOCK: TXP
 * = 0 / RXP = 0. TryRead: OVR or CRCE -> ERR_HW, RXDR not read, *frame unchanged (recovery: capture
 * the flag, stop the traffic, ClearFlags, then read). MODF -> ERR_HW.
 * Success is a FIFO transfer, not the end of the frame on the line (EOT / TXC). TryWrite: frame
 * wider than data_bits -> PARAM. */
/* Caller: bound of the polling loop; clear the error flags; wait EOT before SPI_Disable. */
/* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
SPL_Status SPI_TryWrite(SPI_TypeDef *instance, uint32_t frame);
/* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
SPL_Status SPI_TryRead(SPI_TypeDef *instance, uint32_t *frame);

/* SPI-10 / 11 flag bits (SR and IFCR positions). SPI_CLEAR_ALL: bits IFCR can clear in SPI mode. */
#define SPI_FLAG_RXP SPI_SR_RXP
#define SPI_FLAG_TXP SPI_SR_TXP
#define SPI_FLAG_DXP SPI_SR_DXP
#define SPI_FLAG_EOT SPI_SR_EOT
#define SPI_FLAG_TXTF SPI_SR_TXTF
#define SPI_FLAG_UDR SPI_SR_UDR
#define SPI_FLAG_OVR SPI_SR_OVR
#define SPI_FLAG_CRCE SPI_SR_CRCE
#define SPI_FLAG_MODF SPI_SR_MODF
#define SPI_FLAG_TSERF SPI_SR_TSERF
#define SPI_FLAG_SUSP SPI_SR_SUSP
#define SPI_FLAG_TXC SPI_SR_TXC
#define SPI_FLAGS_ALL 0x1FFFU /* SR[12:0] (bit 8 TIFRE is always 0, TI mode is out of scope) */
#define SPI_CLEAR_ALL                                                                              \
    (SPI_FLAG_EOT | SPI_FLAG_TXTF | SPI_FLAG_UDR | SPI_FLAG_OVR | SPI_FLAG_CRCE | SPI_FLAG_MODF |  \
     SPI_FLAG_TSERF | SPI_FLAG_SUSP)
/* Level: PARAM[F] */
SPL_Status SPI_GetFlags(const SPI_TypeDef *instance, uint32_t *flags);
/* IFCR = flags, then SR read back. Clear only what was captured. Clear OVR after the RxFIFO is
 * read, UDR after TXFIFO data was written, MODF with NSS inactive. */
/* Level: PARAM[F] */
SPL_Status SPI_ClearFlags(SPI_TypeDef *instance, uint32_t flags);

/* SPI-12. status = SR & (RXWNE | RXPLVL); RXPLVL is meaningful for frames up to 16 bits (it reads
 * 00 above; a single 17..24 bit frame shows in neither RXWNE nor RXPLVL, use RXP with FTHLV = 0).
 */
#define SPI_FIFO_RXWNE SPI_SR_RXWNE
#define SPI_FIFO_RXPLVL_Pos SPI_SR_RXPLVL_Pos
#define SPI_FIFO_RXPLVL_Msk SPI_SR_RXPLVL
/* Level: PARAM[F] */
SPL_Status SPI_GetFifoStatus(const SPI_TypeDef *instance, uint32_t *status);
/* SPI-13. Raw TXCRC / RXCRC, reliable after EOT or CRCE; read before SPI_Disable (the RM disagrees
 * on whether SPE = 0 clears them). CRCEN = 0 -> STATE. */
/* Level: PARAM[F] STATE[F] */
SPL_Status SPI_GetCrc(const SPI_TypeDef *instance, uint32_t *tx_crc, uint32_t *rx_crc);

/* SPI-14 interrupt sources (IER bit positions). TIFRE (TI mode) is not offered. */
#define SPI_IT_RXP SPI_IER_RXPIE
#define SPI_IT_TXP SPI_IER_TXPIE
#define SPI_IT_DXP SPI_IER_DXPIE
#define SPI_IT_EOT SPI_IER_EOTIE /* EOT, SUSP and TXC */
#define SPI_IT_TXTF SPI_IER_TXTFIE
#define SPI_IT_UDR SPI_IER_UDRIE
#define SPI_IT_OVR SPI_IER_OVRIE
#define SPI_IT_CRCE SPI_IER_CRCEIE
#define SPI_IT_MODF SPI_IER_MODFIE
#define SPI_IT_TSERF SPI_IER_TSERFIE
#define SPI_IT_ALL 0x6FFU
/* ERRATA ES0392 2.22.4: enabling TXP (and EOT with TSIZE = 0) while SPE = 0 -> STATE. TXPIE / DXPIE
 * are cleared by hardware when TXTF is set. Read-modify-write of IER: one writer per instance. */
/* Level: PARAM[F] STATE[F] */
SPL_Status SPI_ITConfig(SPI_TypeDef *instance, uint32_t it_mask, uint8_t enable);

/* SPI-15 / 16. DMA request bits, one per call (CFG1 TXDMAEN / RXDMAEN, writable with SPE = 1; the
 * other direction and the configuration are kept). STATE: simplex mode of the other direction.
 * Start order: DmaRxConfig(1) -> DMA streams -> DmaTxConfig(1) -> SPI_Enable; stop: streams ->
 * SPI_Disable -> both (0). SPI6 requests are served by BDMA (DMAMUX2). */
/* Level: PARAM[F] STATE[F] */
SPL_Status SPI_DmaTxConfig(SPI_TypeDef *instance, uint8_t enable);
/* Level: PARAM[F] STATE[F] */
SPL_Status SPI_DmaRxConfig(SPI_TypeDef *instance, uint8_t enable);

/* SPI-17. Pure arithmetic: *cycles = ceil((2 << prescaler) * cpu_hz / kernel_hz), the CPU cycles of
 * one SCK period (ERRATA ES0392 2.22.2 / 2.22.6 guard). *cycles unchanged on error. */
/* Level: PARAM[F] */
SPL_Status SPI_CalcSckPeriodCycles(uint8_t prescaler, uint32_t kernel_hz, uint32_t cpu_hz,
                                   uint32_t *cycles);

#ifdef __cplusplus
}
#endif
#endif /* STM32H7_SPI_H */
