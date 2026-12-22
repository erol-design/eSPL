#ifndef STM32H7_USART_H
#define STM32H7_USART_H
/* USART / UART / LPUART driver, asynchronous mode (RM0433 Rev 9 sections 48 and 49;
 * Docs/v0.3_USART_CONTRACT.md, USART-1..26).
 *
 * Port source (METHOD section 8): STM32G4_SPL/Src/stm32g4_usart.c + Inc/stm32g4_usart.h at
 * Mcu-Spl commit 8a86666 (v0.13.4 behaviour); differences are listed in the contract ("G4 / G0'dan
 * port edilip degisen beklenti"). Instances: USART1/2/3/6, UART4/5/7/8, LPUART1
 * (IS_UART_INSTANCE || IS_LPUART_INSTANCE); any other pointer -> SPL_ERR_PARAM.
 *
 * Caller duties: bus clock (RCC_EnablePeriphClock), kernel clock selection and value
 * (RCC_SetUsartKernelSource / RCC_GetUsartKernelClock -> kernel_hz), GPIO alternate function
 * (half duplex: TX open drain + pull-up, RM0433 48.5.15), NVIC, DMA stream / DMAMUX1 / TRBUFF
 * (ERRATA ES0392 2.20.4, DMA module).
 * Half duplex and RS-485: direction control (driver enable, TX / RX switching), discarding the
 * echo of the bytes the node sent itself, and message framing (frame boundaries, idle or receiver
 * timeout use) are caller duties (CCL-2 UART-04, UART-07); the driver only sets HDSEL / RTOR.
 * ERRATA ES0392 2.20.3: data corruption on a noisy RX line (glitch shorter than half a bit in the
 * second half of the stop bit): use a noiseless line or a filter (board duty).
 * ERRATA ES0392 2.20.5: auto baud is not offered; ABREN is never set or cleared.
 * ERRATA ES0392 2.20.6: ONEBIT is always written 0 (NE stays meaningful).
 *
 * Error flags are never cleared silently: TryRead* returns SPL_ERR_HW without reading RDR; clear
 * with USART_ClearErrorFlags. With DMA reception and DDRE = 0 a bad byte is not transferred (RXNE
 * kept 0, RM0433 48.8.4): the error is only visible in ISR / EIE; with DDRE = 1 disable DMAR (or
 * USART_DiscardRx) before clearing the error flag. 32-bit register accesses only. */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* USART_InitExTypeDef.word_length */
#define USART_WORDLENGTH_7B 7U
#define USART_WORDLENGTH_8B 8U
#define USART_WORDLENGTH_9B 9U
/* USART_InitExTypeDef.parity */
#define USART_PARITY_NONE 0U
#define USART_PARITY_EVEN 1U
#define USART_PARITY_ODD 2U
/* USART_InitExTypeDef.stop_bits (= CR2.STOP). 0.5 / 1.5 are smartcard only (RM0433 48.5.6):
 * SPL_ERR_UNSUPPORTED on every instance in v0.3. */
#define USART_STOPBITS_1 0U
#define USART_STOPBITS_0_5 1U
#define USART_STOPBITS_2 2U
#define USART_STOPBITS_1_5 3U
/* USART_InitExTypeDef.oversampling. LPUART1 has no OVER8 -> x8 UNSUPPORTED. */
#define USART_OVERSAMPLING_16 0U
#define USART_OVERSAMPLING_8 1U
/* USART_InitExTypeDef.prescaler: PRESC.PRESCALER code (RM0433 48.8.14 / 49.7.12). */
#define USART_PRESC_DIV1 0U
#define USART_PRESC_DIV2 1U
#define USART_PRESC_DIV4 2U
#define USART_PRESC_DIV6 3U
#define USART_PRESC_DIV8 4U
#define USART_PRESC_DIV10 5U
#define USART_PRESC_DIV12 6U
#define USART_PRESC_DIV16 7U
#define USART_PRESC_DIV32 8U
#define USART_PRESC_DIV64 9U
#define USART_PRESC_DIV128 10U
#define USART_PRESC_DIV256 11U
/* USART_InitExTypeDef.direction (bit mask, at least one bit). */
#define USART_DIR_TX 0x01U
#define USART_DIR_RX 0x02U
/* USART_InitExTypeDef.flow_control */
#define USART_FLOW_NONE 0U
#define USART_FLOW_RTS 1U
#define USART_FLOW_CTS 2U
#define USART_FLOW_RTS_CTS 3U
/* USART_InitExTypeDef.options (bit mask) */
#define USART_OPT_MSBFIRST 0x01U
#define USART_OPT_SWAP 0x02U
#define USART_OPT_TXINV 0x04U
#define USART_OPT_RXINV 0x08U
#define USART_OPT_DATAINV 0x10U
#define USART_OPT_HALF_DUPLEX 0x20U

/* kernel_hz: usart_ker_ck / lpuart_ker_ck before PRESC, 1..125 MHz (RM0433 Table 60). */
typedef struct
{
    uint32_t kernel_hz;
    uint32_t baudrate;
    uint8_t word_length;
    uint8_t parity;
    uint8_t stop_bits;
    uint8_t oversampling;
    uint8_t prescaler;
    uint8_t direction;
    uint8_t flow_control;
    uint8_t options;
} USART_InitExTypeDef;

/* USART-1. UE = 0 only. Writes PRESC, BRR, CR2, CR3, CR1 (UE, FIFOEN and every interrupt enable 0);
 * GTPR / RTOR / RQR / ICR untouched. LPUART1: BRR 0x300..0xFFFFF, 3 baud <= f <= 4096 baud.
 * Each divider (x16 USARTDIV, x8 USARTDIV / 2, LPUART BRR = 256 f / baud) is the one of the two next
 * to the ideal value whose rate is nearer to baudrate (equal error: the smaller); a nearest divider
 * outside its range is PARAM, never clamped.
 * ERRATA ES0392 2.21.2: LPUART1 with 0x300 < BRR < 0x400 (kernel / baud ratio non-integer in
 * 3..4, e.g. 32768 Hz / 9600 Bd) -> SPL_ERR_PARAM; raise the kernel clock or lower the baud. */
/* Level: PARAM[F] STATE[F] UNSUPPORTED[F] */
SPL_Status USART_InitEx(USART_TypeDef *instance, const USART_InitExTypeDef *cfg);
/* USART-2. STATE when BRR is below the instance minimum (USART 0x10, LPUART 0x300). */
/* Level: PARAM[F] STATE[F] */
SPL_Status USART_Enable(USART_TypeDef *instance);
/* USART-3. STATE: DMAT/DMAR set (disable the DMA stream, then USART_DmaTxConfig/RxConfig 0);
 * BUSY: UE = 1 and TC = 0; ERR_HW: PE/FE/NE/ORE set (UE = 0 would reset them: clear first). */
/* Level: PARAM[F] STATE[F] HW[r] BUSY[r] */
SPL_Status USART_Disable(USART_TypeDef *instance);
/* USART-4. UE = 0 at once: frame cut, ISR flags (errors included) reset by hardware. */
/* Level: PARAM[F] */
SPL_Status USART_Abort(USART_TypeDef *instance);

/* FIFO thresholds (CR3 TXFTCFG / RXFTCFG). EMPTY_FULL = TXFIFO empty / RXFIFO full. */
#define USART_FIFO_THRESHOLD_1_8 0U
#define USART_FIFO_THRESHOLD_1_4 1U
#define USART_FIFO_THRESHOLD_1_2 2U
#define USART_FIFO_THRESHOLD_3_4 3U
#define USART_FIFO_THRESHOLD_7_8 4U
#define USART_FIFO_THRESHOLD_EMPTY_FULL 5U
/* USART-5. UE = 0 only. LPUART1 + 1/2 threshold -> UNSUPPORTED (RM0433 49.7.4 lists "110").
 * enable = 0 while RXFFIE/TXFEIE/RXFTIE/TXFTIE is set -> STATE (disable those interrupts first). */
/* Level: PARAM[F] STATE[F] UNSUPPORTED[F] */
SPL_Status USART_FifoConfig(USART_TypeDef *instance, uint8_t enable, uint8_t tx_threshold,
                            uint8_t rx_threshold);
/* USART-6. RTOR = timeout_bits (0..0xFFFFFF, BLEN = 0), then CR2.RTOEN. UE = 1 allowed. LPUART1 ->
 * UNSUPPORTED. A value <= the running counter sets RTOF at once (RM0433 48.8.7). */
/* Level: PARAM[F] UNSUPPORTED[F] */
SPL_Status USART_RtoConfig(USART_TypeDef *instance, uint8_t enable, uint32_t timeout_bits);

/* USART-7..10. Non-blocking single data access. WOULD_BLOCK: TXE/TXFNF = 0 / RXNE/RXFNE = 0.
 * 8-bit variants -> STATE with a 9-bit data field (M = 01, PCE = 0). TryWrite9: data wider than
 * the data field (9/8/7 bits minus parity) -> PARAM. TryRead*: PE/FE/NE/ORE -> SPL_ERR_HW, RDR not
 * read. TryRead9 returns RDR[8:0] raw (parity bit included when PCE = 1). */
/* Level: PARAM[F] STATE[F] WOULD_BLOCK[r] */
SPL_Status USART_TryWrite(USART_TypeDef *instance, uint8_t data);
/* Level: PARAM[F] STATE[F] WOULD_BLOCK[r] */
SPL_Status USART_TryWrite9(USART_TypeDef *instance, uint16_t data);
/* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
SPL_Status USART_TryRead(USART_TypeDef *instance, uint8_t *data);
/* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
SPL_Status USART_TryRead9(USART_TypeDef *instance, uint16_t *data);

/* USART-11. tx_ready = TE && TEACK, rx_ready = RE && REACK. UE = 0 -> STATE. */
/* Level: PARAM[F] STATE[F] */
SPL_Status USART_Ready(const USART_TypeDef *instance, uint8_t *tx_ready, uint8_t *rx_ready);

/* USART-12 status bits (ISR positions). FIFOEN = 0 -> STATE. */
#define USART_FIFO_STATUS_RXFNE USART_ISR_RXNE_RXFNE
#define USART_FIFO_STATUS_TXFNF USART_ISR_TXE_TXFNF
#define USART_FIFO_STATUS_TXFE USART_ISR_TXFE
#define USART_FIFO_STATUS_RXFF USART_ISR_RXFF
#define USART_FIFO_STATUS_RXFT USART_ISR_RXFT
#define USART_FIFO_STATUS_TXFT USART_ISR_TXFT
/* Level: PARAM[F] STATE[F] */
SPL_Status USART_GetFifoStatus(const USART_TypeDef *instance, uint32_t *status);

/* USART-13 / 14. Error flags at ISR positions. Clear only what was captured. */
#define USART_ERRORS_ALL 0x0FU /* PE | FE | NE | ORE */
/* Level: PARAM[F] */
SPL_Status USART_ErrorFlags(const USART_TypeDef *instance, uint32_t *errors);
/* Level: PARAM[F] */
SPL_Status USART_ClearErrorFlags(USART_TypeDef *instance, uint32_t errors);

/* USART-15 / 16. RQR.RXFRQ (discard RX FIFO / RDR; error flags untouched) / RQR.TXFRQ (FIFO mode
 * only). UE = 0 -> STATE. */
/* Level: PARAM[F] STATE[F] */
SPL_Status USART_DiscardRx(USART_TypeDef *instance);
/* Level: PARAM[F] STATE[F] */
SPL_Status USART_FlushTx(USART_TypeDef *instance);

/* USART-17..22. Flag snapshots and ICR clears (ISR read back after each clear). RTO: LPUART1 ->
 * UNSUPPORTED. */
/* Level: PARAM[F] */
SPL_Status USART_TxComplete(const USART_TypeDef *instance, uint8_t *complete);
/* Level: PARAM[F] */
SPL_Status USART_ClearTxComplete(USART_TypeDef *instance);
/* Level: PARAM[F] */
SPL_Status USART_IdleDetected(const USART_TypeDef *instance, uint8_t *idle);
/* Level: PARAM[F] */
SPL_Status USART_ClearIdle(USART_TypeDef *instance);
/* Level: PARAM[F] UNSUPPORTED[F] */
SPL_Status USART_RtoDetected(const USART_TypeDef *instance, uint8_t *rto);
/* Level: PARAM[F] UNSUPPORTED[F] */
SPL_Status USART_ClearRto(USART_TypeDef *instance);

/* USART-23 interrupt sources. FIFO sources need FIFOEN = 1 to be enabled (else STATE). */
#define USART_IT_RXNE 0x001U /* CR1.RXFNEIE / RXNEIE (also ORE) */
#define USART_IT_TXE 0x002U  /* CR1.TXFNFIE / TXEIE */
#define USART_IT_TC 0x004U   /* CR1.TCIE */
#define USART_IT_IDLE 0x008U /* CR1.IDLEIE */
#define USART_IT_PE 0x010U   /* CR1.PEIE */
#define USART_IT_ERR 0x020U  /* CR3.EIE */
#define USART_IT_RTO 0x040U  /* CR1.RTOIE (not LPUART1) */
#define USART_IT_RXFF 0x080U /* CR1.RXFFIE */
#define USART_IT_TXFE 0x100U /* CR1.TXFEIE */
#define USART_IT_RXFT 0x200U /* CR3.RXFTIE */
#define USART_IT_TXFT 0x400U /* CR3.TXFTIE */
#define USART_IT_FIFO_ALL (USART_IT_RXFF | USART_IT_TXFE | USART_IT_RXFT | USART_IT_TXFT)
#define USART_IT_ALL 0x7FFU
/* Read-modify-write of CR1 / CR3: one writer per instance. */
/* Level: PARAM[F] STATE[F] UNSUPPORTED[F] */
SPL_Status USART_ITConfig(USART_TypeDef *instance, uint32_t it_mask, uint8_t enable);

/* USART-24 / 25 / 26. DMA request bits, one per call (the other direction and DDRE are kept).
 * LPUART1 -> UNSUPPORTED (BDMA, v0.4). DDRE: UE = 0 only.
 * ERRATA ES0392 2.20.4: the DMA stream serving a USART needs TRBUFF (DMA module). Disable order:
 * TX: stream done or stopped -> DMA_StreamFinish -> TC = 1 -> DmaTxConfig(0); RX: stream stopped ->
 * DMA_StreamFinish -> DmaRxConfig(0); then USART_Disable. */
/* Level: PARAM[F] STATE[F] UNSUPPORTED[F] */
SPL_Status USART_DmaTxConfig(USART_TypeDef *instance, uint8_t enable);
/* Level: PARAM[F] STATE[F] UNSUPPORTED[F] */
SPL_Status USART_DmaRxConfig(USART_TypeDef *instance, uint8_t enable);
/* Level: PARAM[F] STATE[F] UNSUPPORTED[F] */
SPL_Status USART_DdreConfig(USART_TypeDef *instance, uint8_t enable);

#ifdef __cplusplus
}
#endif
#endif /* STM32H7_USART_H */
