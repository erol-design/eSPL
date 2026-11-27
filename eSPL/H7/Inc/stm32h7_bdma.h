#ifndef STM32H7_BDMA_H
#define STM32H7_BDMA_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* BDMA channels + DMAMUX2 request routing (RM0433 Rev 9 sections 16 and 17,
 * Docs/v0.4_BDMA_CONTRACT.md). BDMA is the D3 domain DMA: it serves LPUART1, SPI6, I2C4, SAI4 and
 * ADC3 (DMAMUX2 requests below) and reaches only SRAM4, backup SRAM and the AHB4 / APB4
 * peripherals (RM0433 Table 3). No static state, no waits.
 *
 * Channel handle: one of BDMA_Channel0..BDMA_Channel7 (CMSIS); any other pointer is SPL_ERR_PARAM.
 * BDMA channel n uses DMAMUX2 channel n (RM0433 17.3.3).
 *
 * Caller duties: RCC_PERIPH_BDMA clock (it also clocks DMAMUX2, RM0433 8.7.43) and
 * RCC_PERIPH_BKPRAM and PWR_CR1.DBP (backup domain write access, RM0433 6.8.1: "Access to ...
 * backup SRAM disabled" while 0; the driver does not check it) when a backup SRAM buffer is used,
 * NVIC (BDMA_Channel0..7_IRQn), the peripheral side (LPUART / SPI6 / I2C4 request bits after
 * BDMA_ChannelStart; stop the peripheral request before BDMA_ChannelStop), keeping the
 * BDMA_ChannelConfig given to BDMA_ChannelStart unchanged for BDMA_ChannelFinish, and the clean of
 * the refilled half / buffer of a circular or double-buffer memory-to-peripheral ring.
 *
 * Buffers: RAM only (SRAM4, backup SRAM), 32-byte aligned with a size that is a multiple of 32,
 * whatever the D-cache state (same rule as DMA1/2, user decision 2026-11-12). Everything else
 * (AXI SRAM, SRAM1..3, flash, ITCM/DTCM, external memory) is not reachable by BDMA and is
 * SPL_ERR_PARAM. NULL is a valid ITCM address on H743 but is not BDMA-reachable either.
 * Cache maintenance: BDMA_ChannelStart cleans the buffers BDMA reads and cleans+invalidates the
 * buffers BDMA writes; BDMA_ChannelFinish invalidates the buffer BDMA wrote (D-cache on only).
 *
 * ERRATA ES0392 2.4.1: CGIF written while the channel is enabled can stop the automatic disable
 * at a transfer error; BDMA_ChannelClearFlags refuses BDMA_FLAG_GI with EN = 1 (clear TC / HT / TE
 * individually). ERRATA ES0392 2.5.4: DMAMUX2_CxCR is written with one full store, SE = 0 and
 * SPOL = 00. DMAMUX synchronization, event generation and request generator are not used. */

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum
{
    BDMA_DIR_P2M = 0U, /* DIR = 0 */
    BDMA_DIR_M2P = 1U, /* DIR = 1 */
    BDMA_DIR_M2M = 2U  /* MEM2MEM = 1, DIR = 0: source = periph side, destination = memory side */
} BDMA_Dir;

typedef enum
{
    BDMA_SIZE_8 = 0U,
    BDMA_SIZE_16 = 1U,
    BDMA_SIZE_32 = 2U
} BDMA_Size;

typedef enum
{
    BDMA_PRIO_LOW = 0U,
    BDMA_PRIO_MEDIUM = 1U,
    BDMA_PRIO_HIGH = 2U,
    BDMA_PRIO_VERY_HIGH = 3U
} BDMA_Priority;

typedef enum
{
    BDMA_PART_ALL = 0U,         /* the whole buffer (or both buffers of a double-buffer config) */
    BDMA_PART_FIRST_HALF = 1U,  /* circular P2M ring, single buffer */
    BDMA_PART_SECOND_HALF = 2U, /* circular P2M ring, single buffer */
    BDMA_PART_BUF0 = 3U,        /* double-buffer P2M: memory 0 (CM0AR) */
    BDMA_PART_BUF1 = 4U         /* double-buffer P2M: memory 1 (CM1AR) */
} BDMA_Part;

/* Channel flags (relative bit positions inside the 4-bit group of ISR / IFCR, RM0433 16.6.1).
 * BDMA_FLAG_TC / HT / TE also form BDMA_ChannelConfig.irq_mask (TC -> TCIE, HT -> HTIE,
 * TE -> TEIE). BDMA_FLAG_GI is a status / clear flag only. */
#define BDMA_FLAG_GI 0x1U
#define BDMA_FLAG_TC 0x2U
#define BDMA_FLAG_HT 0x4U
#define BDMA_FLAG_TE 0x8U
#define BDMA_FLAG_EVENTS 0xEU
#define BDMA_FLAG_ALL 0xFU

/* DMAMUX2 request identifiers, RM0433 Rev 9 Table 128 (CMSIS has no names). IDs 1-8 (request
 * generator) and 18-31 (reserved) are SPL_ERR_PARAM, as is every value above 31 (DMAREQ_ID is 5
 * bits). 0 = no request (memory-to-memory only). */
#define BDMA_REQ_NONE 0U
#define BDMA_REQ_LPUART1_RX 9U
#define BDMA_REQ_LPUART1_TX 10U
#define BDMA_REQ_SPI6_RX 11U
#define BDMA_REQ_SPI6_TX 12U
#define BDMA_REQ_I2C4_RX 13U
#define BDMA_REQ_I2C4_TX 14U
#define BDMA_REQ_SAI4_A 15U
#define BDMA_REQ_SAI4_B 16U
#define BDMA_REQ_ADC3 17U

/* NDT counts transfers in items (no packing, no FIFO: a size difference zero-extends or truncates
 * each item, RM0433 Table 120, valid for PINC = MINC = 1). DIR = 0 (P2M, M2M): every item is read
 * with PSIZE and written with MSIZE. DIR = 1 (M2P): read with MSIZE, written with PSIZE. */
typedef struct
{
    BDMA_Dir dir;
    uint32_t request;         /* DMAMUX2 DMAREQ_ID (BDMA_REQ_*); memory-to-memory: BDMA_REQ_NONE */
    uint32_t periph_addr;     /* P2M source / M2P destination register; M2M: source memory */
    uint32_t periph_buf_size; /* M2M only: source buffer size in bytes; P2M/M2P: 0 */
    uint32_t mem_addr;      /* memory side, CM0AR (P2M destination, M2P source, M2M destination) */
    uint32_t mem_buf_size;  /* memory 0 buffer size in bytes */
    uint32_t mem1_addr;     /* double_buffer = 1: CM1AR; else 0 */
    uint32_t mem1_buf_size; /* double_buffer = 1: memory 1 buffer size in bytes; else 0 */
    uint32_t count;         /* NDT in items, 1..65535 (per buffer in double-buffer mode) */
    BDMA_Size psize;
    BDMA_Size msize;
    uint32_t pinc;          /* 0/1 */
    uint32_t minc;          /* 0/1 */
    uint32_t circular;      /* 0/1 */
    uint32_t double_buffer; /* 0/1: DBM; needs circular = 1, not M2M; CT starts at memory 0 */
    BDMA_Priority priority;
    uint32_t irq_mask; /* BDMA_FLAG_TC | HT | TE subset */
} BDMA_ChannelConfig;

typedef struct
{
    uint32_t flags;     /* BDMA_FLAG_* of the channel (GI, TC, HT, TE) */
    uint32_t enabled;   /* CCR.EN */
    uint32_t remaining; /* CNDTR (remaining items) */
    uint32_t target;    /* CCR.CT: 0 = memory 0, 1 = memory 1 (double-buffer mode) */
} BDMA_ChannelStatus;

/* BDMA-1: validate, cache maintenance (D-cache on), CPAR, CM0AR, CM1AR (double buffer), CNDTR,
 * CCR (EN = 0), DMAMUX2 CxCR, DMB, CCR (EN = 1). STATE: clock off, backup SRAM clock off, any
 * channel flag set except TE (stale TC / HT / GI: ClearFlags first), same request active on another
 * channel. ERR_HW: TEIF set (EN cannot be set while TEIF is set). EN = 1 (provisional, onay
 * bekliyor; every level, code review O-2): SPL_BUSY while a normal transfer is still counting down
 * (NDT != 0), SPL_ERR_STATE for a finished normal transfer (NDT = 0, EN stays 1: call
 * BDMA_ChannelStop first) or a circular ring. */
/* Level: PARAM[F] STATE[F,r] HW[r] BUSY[r] */
SPL_Status BDMA_ChannelStart(BDMA_Channel_TypeDef *channel, const BDMA_ChannelConfig *cfg);
/* BDMA-2: requests EN = 0. OK = EN reads 0. SPL_BUSY after the write when EN is still 1
 * (METHOD 1.3 exception); calling again repeats the write. The caller stops the peripheral's DMA
 * request first (RM0433 16.4.5: no transfer may be in flight on the master port). */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status BDMA_ChannelStop(BDMA_Channel_TypeDef *channel);
/* BDMA-3: SPL_ERR_HW when TE is set (*st still filled); flags are not cleared. */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status BDMA_ChannelGetStatus(BDMA_Channel_TypeDef *channel, BDMA_ChannelStatus *st);
/* BDMA-4: one write of the requested flags to IFCR, then ISR read back. flags is a non-zero subset
 * of BDMA_FLAG_ALL. ERRATA ES0392 2.4.1: BDMA_FLAG_GI with EN = 1 is SPL_ERR_STATE. */
/* Level: PARAM[F] STATE[F] */
SPL_Status BDMA_ChannelClearFlags(BDMA_Channel_TypeDef *channel, uint32_t flags);
/* BDMA-5: registers and DMAMUX2 CxCR to reset values, channel flags cleared. EN = 1: same result as
 * BDMA_ChannelStart (BUSY while counting down, STATE when finished or circular; every level;
 * provisional). */
/* Level: PARAM[F] STATE[F,r] BUSY[r] */
SPL_Status BDMA_ChannelDeInit(BDMA_Channel_TypeDef *channel);
/* BDMA-6: before the CPU reads a buffer BDMA wrote: invalidates it (D-cache on). cfg must be the
 * unchanged structure given to BDMA_ChannelStart (buffer sizes and a larger count cannot be
 * checked). SPL_ERR_HW when TEIF is set (the faulty channel was disabled by hardware, the data is
 * not valid; checked first, no maintenance, every level). EN = 0 (Stop or error; a normal end
 * leaves EN = 1) proves nothing, so OK needs evidence at every level (provisional, onay bekliyor,
 * code review O-3): the flag of the part (ALL / BUF0 / BUF1 / second half: TCIF, first half: HTIF)
 * or, for ALL in normal mode, NDT = 0; without it SPL_ERR_STATE (nothing will progress: not BUSY).
 * OK is still not a completion proof after an abort (RM 16.4.5, open item BDMA-A15). EN = 1, normal
 * mode: OK only with TCIF set (else SPL_BUSY; EN may stay 1 after the last transfer). EN = 1,
 * circular: ALL is SPL_ERR_STATE; halves need HTIF (first) / TCIF (second); double-buffer BUF0 /
 * BUF1 need TCIF and CT on the other memory. Flags are not cleared. */
/* Level: PARAM[F] STATE[F,r] HW[r] BUSY[r] */
SPL_Status BDMA_ChannelFinish(BDMA_Channel_TypeDef *channel, const BDMA_ChannelConfig *cfg,
                              BDMA_Part part);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_BDMA_H */
