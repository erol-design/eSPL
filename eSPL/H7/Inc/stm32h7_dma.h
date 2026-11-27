#ifndef STM32H7_DMA_H
#define STM32H7_DMA_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* DMA1/DMA2 streams + DMAMUX1 request routing (RM0433 Rev 9 sections 15 and 17,
 * Docs/v0.3_DMA_CONTRACT.md). No static state, no waits.
 *
 * Stream handle: one of DMA1_Stream0..DMA1_Stream7, DMA2_Stream0..DMA2_Stream7 (CMSIS); any other
 * pointer is SPL_ERR_PARAM. DMA1 stream n uses DMAMUX1 channel n, DMA2 stream n channel 8 + n.
 *
 * Caller duties: RCC_PERIPH_DMA1/DMA2 clock (it also clocks DMAMUX1), RCC_PERIPH_SRAM1/2/3 for D2
 * SRAM buffers, NVIC, the peripheral side (USART DMAT/DMAR after DMA_StreamStart), keeping the
 * DMA_StreamConfig given to DMA_StreamStart unchanged for DMA_StreamFinish, and the clean of the
 * refilled half of a circular memory-to-peripheral ring.
 *
 * Buffers (RAM: AXI SRAM, SRAM1..3, SRAM4, backup SRAM) are 32-byte aligned with a size that is a
 * multiple of 32, whatever the D-cache state (user decision 2026-11-12); ITCM/DTCM are not
 * reachable by DMA1/2 (RM0433 Table 3) and are SPL_ERR_PARAM. Flash is a source only.
 * Cache maintenance: DMA_StreamStart cleans the buffers DMA reads and cleans+invalidates the
 * buffers DMA writes; DMA_StreamFinish invalidates the buffer DMA wrote (D-cache on only).
 *
 * ERRATA ES0392 2.20.4: DMA_SxCR.TRBUFF is derived from the request (1 only for U(S)ART requests);
 * it is not a configuration field. ERRATA ES0392 2.5.4: DMAMUX1_CxCR is written with one full
 * store, SE = 0 and SPOL = 00. DMAMUX synchronization and request generator are not used. */

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum
{
    DMA_DIR_P2M = 0U, /* DIR = 00, RM0433 Table 110 */
    DMA_DIR_M2P = 1U,
    DMA_DIR_M2M = 2U
} DMA_Dir;

typedef enum
{
    DMA_SIZE_8 = 0U,
    DMA_SIZE_16 = 1U,
    DMA_SIZE_32 = 2U
} DMA_Size;

typedef enum
{
    DMA_PRIO_LOW = 0U,
    DMA_PRIO_MEDIUM = 1U,
    DMA_PRIO_HIGH = 2U,
    DMA_PRIO_VERY_HIGH = 3U
} DMA_Priority;

typedef enum
{
    DMA_FIFO_DIRECT = 0U,
    DMA_FIFO_TH_1_4 = 1U,
    DMA_FIFO_TH_1_2 = 2U,
    DMA_FIFO_TH_3_4 = 3U,
    DMA_FIFO_TH_FULL = 4U
} DMA_Fifo;

typedef enum
{
    DMA_PART_ALL = 0U,
    DMA_PART_FIRST_HALF = 1U,
    DMA_PART_SECOND_HALF = 2U
} DMA_Part;

/* Stream flags (relative bit positions of LISR/HISR, before the per-stream shift; RM0433 15.5.1).
 * Also used as interrupt enable mask in DMA_StreamConfig.irq_mask. */
#define DMA_FLAG_FE 0x01U
#define DMA_FLAG_DME 0x04U
#define DMA_FLAG_TE 0x08U
#define DMA_FLAG_HT 0x10U
#define DMA_FLAG_TC 0x20U
#define DMA_FLAG_ALL 0x3DU
#define DMA_FLAG_ERRORS 0x0DU

/* DMAMUX1 request identifiers, RM0433 Rev 9 Table 124 (CMSIS has no names). IDs 1-8 (request
 * generator), 54 and 116-127 (reserved) are SPL_ERR_PARAM; 76-78 (CRYP/HASH, absent on H743) are
 * SPL_ERR_UNSUPPORTED and have no name here. 0 = no request (memory-to-memory only). */
#define DMA_REQ_NONE 0U
#define DMA_REQ_ADC1 9U
#define DMA_REQ_ADC2 10U
#define DMA_REQ_TIM1_CH1 11U
#define DMA_REQ_TIM1_CH2 12U
#define DMA_REQ_TIM1_CH3 13U
#define DMA_REQ_TIM1_CH4 14U
#define DMA_REQ_TIM1_UP 15U
#define DMA_REQ_TIM1_TRIG 16U
#define DMA_REQ_TIM1_COM 17U
#define DMA_REQ_TIM2_CH1 18U
#define DMA_REQ_TIM2_CH2 19U
#define DMA_REQ_TIM2_CH3 20U
#define DMA_REQ_TIM2_CH4 21U
#define DMA_REQ_TIM2_UP 22U
#define DMA_REQ_TIM3_CH1 23U
#define DMA_REQ_TIM3_CH2 24U
#define DMA_REQ_TIM3_CH3 25U
#define DMA_REQ_TIM3_CH4 26U
#define DMA_REQ_TIM3_UP 27U
#define DMA_REQ_TIM3_TRIG 28U
#define DMA_REQ_TIM4_CH1 29U
#define DMA_REQ_TIM4_CH2 30U
#define DMA_REQ_TIM4_CH3 31U
#define DMA_REQ_TIM4_UP 32U
#define DMA_REQ_I2C1_RX 33U
#define DMA_REQ_I2C1_TX 34U
#define DMA_REQ_I2C2_RX 35U
#define DMA_REQ_I2C2_TX 36U
#define DMA_REQ_SPI1_RX 37U
#define DMA_REQ_SPI1_TX 38U
#define DMA_REQ_SPI2_RX 39U
#define DMA_REQ_SPI2_TX 40U
#define DMA_REQ_USART1_RX 41U
#define DMA_REQ_USART1_TX 42U
#define DMA_REQ_USART2_RX 43U
#define DMA_REQ_USART2_TX 44U
#define DMA_REQ_USART3_RX 45U
#define DMA_REQ_USART3_TX 46U
#define DMA_REQ_TIM8_CH1 47U
#define DMA_REQ_TIM8_CH2 48U
#define DMA_REQ_TIM8_CH3 49U
#define DMA_REQ_TIM8_CH4 50U
#define DMA_REQ_TIM8_UP 51U
#define DMA_REQ_TIM8_TRIG 52U
#define DMA_REQ_TIM8_COM 53U
#define DMA_REQ_TIM5_CH1 55U
#define DMA_REQ_TIM5_CH2 56U
#define DMA_REQ_TIM5_CH3 57U
#define DMA_REQ_TIM5_CH4 58U
#define DMA_REQ_TIM5_UP 59U
#define DMA_REQ_TIM5_TRIG 60U
#define DMA_REQ_SPI3_RX 61U
#define DMA_REQ_SPI3_TX 62U
#define DMA_REQ_UART4_RX 63U
#define DMA_REQ_UART4_TX 64U
#define DMA_REQ_UART5_RX 65U
#define DMA_REQ_UART5_TX 66U
#define DMA_REQ_DAC_CH1 67U
#define DMA_REQ_DAC_CH2 68U
#define DMA_REQ_TIM6_UP 69U
#define DMA_REQ_TIM7_UP 70U
#define DMA_REQ_USART6_RX 71U
#define DMA_REQ_USART6_TX 72U
#define DMA_REQ_I2C3_RX 73U
#define DMA_REQ_I2C3_TX 74U
#define DMA_REQ_DCMI 75U
#define DMA_REQ_UART7_RX 79U
#define DMA_REQ_UART7_TX 80U
#define DMA_REQ_UART8_RX 81U
#define DMA_REQ_UART8_TX 82U
#define DMA_REQ_SPI4_RX 83U
#define DMA_REQ_SPI4_TX 84U
#define DMA_REQ_SPI5_RX 85U
#define DMA_REQ_SPI5_TX 86U
#define DMA_REQ_SAI1A 87U
#define DMA_REQ_SAI1B 88U
#define DMA_REQ_SAI2A 89U
#define DMA_REQ_SAI2B 90U
#define DMA_REQ_SWPMI_RX 91U
#define DMA_REQ_SWPMI_TX 92U
#define DMA_REQ_SPDIFRX_DAT 93U
#define DMA_REQ_SPDIFRX_CTRL 94U
#define DMA_REQ_HR_REQ1 95U
#define DMA_REQ_HR_REQ2 96U
#define DMA_REQ_HR_REQ3 97U
#define DMA_REQ_HR_REQ4 98U
#define DMA_REQ_HR_REQ5 99U
#define DMA_REQ_HR_REQ6 100U
#define DMA_REQ_DFSDM1_DMA0 101U
#define DMA_REQ_DFSDM1_DMA1 102U
#define DMA_REQ_DFSDM1_DMA2 103U
#define DMA_REQ_DFSDM1_DMA3 104U
#define DMA_REQ_TIM15_CH1 105U
#define DMA_REQ_TIM15_UP 106U
#define DMA_REQ_TIM15_TRIG 107U
#define DMA_REQ_TIM15_COM 108U
#define DMA_REQ_TIM16_CH1 109U
#define DMA_REQ_TIM16_UP 110U
#define DMA_REQ_TIM17_CH1 111U
#define DMA_REQ_TIM17_UP 112U
#define DMA_REQ_SAI3_A 113U
#define DMA_REQ_SAI3_B 114U
#define DMA_REQ_ADC3 115U

typedef struct
{
    DMA_Dir dir;
    uint32_t request;         /* DMAMUX1 DMAREQ_ID (DMA_REQ_*); memory-to-memory: DMA_REQ_NONE */
    uint32_t periph_addr;     /* P2M source / M2P destination register; M2M: source memory */
    uint32_t periph_buf_size; /* M2M only: source buffer size in bytes; P2M/M2P: 0 */
    uint32_t mem_addr;        /* memory side (P2M destination, M2P source, M2M destination) */
    uint32_t mem_buf_size;    /* memory side buffer size in bytes */
    uint32_t count;           /* NDT in PSIZE items, 1..65535 */
    DMA_Size psize;
    DMA_Size msize;
    uint32_t pinc;     /* 0/1 */
    uint32_t minc;     /* 0/1 */
    uint32_t circular; /* 0/1 */
    DMA_Priority priority;
    DMA_Fifo fifo;
    uint32_t irq_mask; /* DMA_FLAG_* subset: TC->TCIE, HT->HTIE, TE->TEIE, DME->DMEIE, FE->FEIE */
} DMA_StreamConfig;

typedef struct
{
    uint32_t flags;       /* DMA_FLAG_* of the stream */
    uint32_t enabled;     /* CR.EN */
    uint32_t remaining;   /* NDTR (remaining items, PSIZE units) */
    uint32_t fifo_status; /* FCR.FS raw 0..5 (meaningless in direct mode) */
} DMA_StreamStatus;

/* DMA-1: validate, cache maintenance (D-cache on), PAR, M0AR, NDTR, FCR, CR (EN = 0), DMAMUX1
 * CxCR, DMB, CR (EN = 1). STATE: clock off, D2 SRAM bank not enabled, any stream flag set, BUSY: EN
 * = 1 in normal mode (STATE: circular; every level, provisional, code review O-2), same request
 * active on another stream. */
/* Level: PARAM[F,r] STATE[F,r] UNSUPPORTED[r] BUSY[r] */
SPL_Status DMA_StreamStart(DMA_Stream_TypeDef *stream, const DMA_StreamConfig *cfg);
/* DMA-2: requests EN = 0. OK = EN reads 0 (registers may be reconfigured; NOT "data in memory":
 * the P2M/M2M FIFO flush may still run, TCIF marks its end). SPL_BUSY after the write when EN is
 * still 1 (METHOD 1.3 exception); calling again repeats the write. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status DMA_StreamStop(DMA_Stream_TypeDef *stream);
/* DMA-3: SPL_ERR_HW when TE, DME or FE is set (*st still filled); flags are not cleared. */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status DMA_StreamGetStatus(DMA_Stream_TypeDef *stream, DMA_StreamStatus *st);
/* DMA-4: one write of the requested flags to LIFCR/HIFCR, then LISR/HISR read back. */
/* Level: PARAM[F] STATE[F] */
SPL_Status DMA_StreamClearFlags(DMA_Stream_TypeDef *stream, uint32_t flags);
/* DMA-5: registers and DMAMUX1 CxCR to reset values, stream flags cleared. EN = 1: BUSY in normal
 * mode, STATE when circular (every level, provisional, code review O-2); SPL_BUSY while a P2M/M2M
 * FIFO flush runs (FIFO mode, FS != empty). */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status DMA_StreamDeInit(DMA_Stream_TypeDef *stream);
/* DMA-6: before the CPU reads a buffer DMA wrote: invalidates it (D-cache on). cfg must be the
 * unchanged structure given to DMA_StreamStart (mem_buf_size and a larger count cannot be checked).
 * SPL_ERR_HW when TEIF is set (checked first, no maintenance, every level). P2M/M2M: OK only when
 * EN = 0 and TCIF is set (else SPL_BUSY); halves of a running
 * circular P2M ring need HTIF (first) / TCIF (second). Flags are not cleared. */
/* Level: PARAM[F,r] STATE[F,r] UNSUPPORTED[r] HW[r] BUSY[r] */
SPL_Status DMA_StreamFinish(DMA_Stream_TypeDef *stream, const DMA_StreamConfig *cfg, DMA_Part part);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_DMA_H */
