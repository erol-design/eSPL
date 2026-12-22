#ifndef STM32H7_FDCAN_LAYOUT_H
#define STM32H7_FDCAN_LAYOUT_H
/* FDCAN message RAM layout and bit timing calculators (RM0433 Rev 9 section 56.4.3, 56.4.5, 56.5.3,
 * 56.5.7; Docs/v0.6_FDCAN_CONTRACT.md FDCAN-1, FDCAN-3). Pure computation: no register or message
 * RAM access, no static mutable state, no revision dependency. Every check is a plain return (the
 * results feed register writes), so the results are the same at every SPL_CHECK_LEVEL.
 *
 * The 10 KB message RAM (2560 words, SRAMCAN_BASE) is shared by FDCAN1 and FDCAN2 and its sections
 * are placed by software; the peripheral does not check for overlap or overflow (RM note). The
 * driver therefore writes only a layout computed here. Section start words are relative to
 * SRAMCAN_BASE (RM does not say so explicitly: HW-176, to be confirmed on the board).
 * Caller duties: none (no hardware access). */
#include <stdint.h>
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define FDCAN_RAM_WORDS_TOTAL 2560U /* 10 KB shared by FDCAN1 and FDCAN2 */
#define FDCAN_STD_FILTER_MAX 128U
#define FDCAN_EXT_FILTER_MAX 64U /* RM text says 128 for XIDFC.LSE, figure and element size say 64 */
#define FDCAN_RX_FIFO_MAX 64U    /* per FIFO */
#define FDCAN_RX_BUFFER_MAX 64U
#define FDCAN_TX_BUFFER_MAX 32U /* dedicated + FIFO / queue */

/* Data field size codes (RXESC F0DS / F1DS / RBDS, TXESC TBDS): 0..7 = 8, 12, 16, 20, 24, 32, 48, 64 bytes. */
#define FDCAN_DATA_SIZE_CODE_MAX 7U

#define FDCAN_TX_MODE_FIFO 0U
#define FDCAN_TX_MODE_QUEUE 1U

/* Per instance message RAM request. Counts are element counts. */
typedef struct
{
    uint16_t std_filters;      /* 0..128 */
    uint16_t ext_filters;      /* 0..64 */
    uint16_t rx_fifo0_count;   /* 0..64 */
    uint16_t rx_fifo1_count;   /* 0..64 */
    uint16_t rx_fifo0_wm;      /* watermark 0..count, 0 = disabled */
    uint16_t rx_fifo1_wm;      /* watermark 0..count, 0 = disabled */
    uint16_t rx_buffers;       /* dedicated Rx buffers 0..64 (the hardware does not store the count) */
    uint16_t tx_buffers;       /* dedicated Tx buffers 0..32 */
    uint16_t tx_fifo_queue;    /* Tx FIFO / queue elements 0..32 */
    uint8_t tx_mode;           /* FDCAN_TX_MODE_FIFO or FDCAN_TX_MODE_QUEUE */
    uint8_t rx_fifo0_size;     /* data field size code 0..7 */
    uint8_t rx_fifo1_size;     /* must equal rx_fifo0_size until HW-175 is closed (U-9) */
    uint8_t rx_buffer_size;    /* data field size code 0..7 */
    uint8_t tx_size;           /* data field size code 0..7 */
    uint8_t reserved;          /* padding, 0 */
} FDCAN_RamConfig;

typedef struct
{
    uint16_t start_word;    /* relative to SRAMCAN_BASE */
    uint16_t count;         /* elements */
    uint16_t element_words; /* words per element */
    uint16_t word_count;    /* count * element_words */
} FDCAN_RamSection;

typedef struct
{
    FDCAN_RamSection std_filters;
    FDCAN_RamSection ext_filters;
    FDCAN_RamSection rx_fifo0;
    FDCAN_RamSection rx_fifo1;
    FDCAN_RamSection rx_buffers;
    FDCAN_RamSection tx_buffers; /* dedicated buffers first, then the FIFO / queue elements */
    uint16_t tx_dedicated;       /* number of dedicated Tx buffers (TXBC.NDTB) */
    uint16_t tx_fifo_queue;      /* number of FIFO / queue elements (TXBC.TFQS) */
    uint16_t rx_fifo0_wm;        /* RXF0C.F0WM (0 = disabled) */
    uint16_t rx_fifo1_wm;        /* RXF1C.F1WM (0 = disabled) */
    uint8_t tx_mode;             /* TXBC.TFQM */
    uint8_t reserved[3];
    uint16_t first_word;         /* start of the instance reservation */
    uint16_t total_words;        /* words used by this instance */
} FDCAN_RamPlanEntry;

/* Words of one element for a data size code (2 header words + data words; 8 bytes: 4 ... 64 bytes: 18).
 * Returns 0 for a code above FDCAN_DATA_SIZE_CODE_MAX (no such element). Pure. */
uint32_t FDCAN_ElementWords(uint32_t size_code);

/* Data bytes for a data size code (8, 12, 16, 20, 24, 32, 48, 64); 0 above FDCAN_DATA_SIZE_CODE_MAX. */
uint32_t FDCAN_DataBytes(uint32_t size_code);

/* FDCAN-1. Places the sections of two instances one after the other (FDCAN1 first), in the order
 * standard filters, extended filters, Rx FIFO 0, Rx FIFO 1, Rx buffers, Tx buffers. cfg2 may be NULL
 * (FDCAN2 unused, *plan2 zeroed with first_word = total of FDCAN1). PARAM (nothing written): NULL
 * pointer; a count above its limit (std 128, ext 64, each Rx FIFO 64, Rx buffers 64, Tx dedicated +
 * FIFO / queue 32); a watermark above its FIFO count; a size code above 7; tx_mode above 1; Rx FIFO 0
 * and FIFO 1 size codes different (U-9, HW-175); errata ES0392 2.24.4: dedicated Tx buffers together
 * with a Tx FIFO (tx_mode FIFO) and, by decision U-3, together with a Tx queue; total above 2560
 * words. */
/* Level: PARAM[r] */
SPL_Status FDCAN_RamPlan(const FDCAN_RamConfig *cfg1, const FDCAN_RamConfig *cfg2,
                         FDCAN_RamPlanEntry *plan1, FDCAN_RamPlanEntry *plan2);

/* Fills cfg with the default request: 16 standard + 8 extended filters, Rx FIFO 0 = 16 x 64 bytes,
 * Rx FIFO 1 = 8 x 64 bytes, no dedicated buffers, an 8 element Tx queue of 64 bytes (608 words). */
/* Level: PARAM[r] */
SPL_Status FDCAN_RamPlanDefault(FDCAN_RamConfig *cfg);

/* Bit timing phases of FDCAN_CalcBitTiming. */
#define FDCAN_PHASE_NOMINAL 0U
#define FDCAN_PHASE_DATA 1U

/* Functional values (as the hardware uses them, programmed value + 1): prescaler, seg1 = Prop_Seg +
 * Phase_Seg1, seg2 = Phase_Seg2, sjw. Bit time = 1 + seg1 + seg2 time quanta. */
typedef struct
{
    uint16_t prescaler; /* nominal 1..512, data 1..32 */
    uint16_t seg1;      /* nominal 1..256, data 1..32 */
    uint16_t seg2;      /* nominal 2..128 (NSJW < NTSEG2), data 1..16 */
    uint16_t sjw;       /* nominal 1..(seg2 - 1), data 1..seg2 */
} FDCAN_BitTiming;

/* True (1) when t fits the register fields and the RM limits of the phase: nominal bit time 4..81 tq
 * (RM text; HW-181), data bit time 4..49 tq (field widths). Pure, no write. */
uint32_t FDCAN_BitTimingValid(uint32_t phase, const FDCAN_BitTiming *t);

/* FDCAN-3. Finds a prescaler, segments and sjw for tq_hz (the time quantum clock: the FDCAN
 * kernel clock after the CCU divider, never above pclk1) so that tq_hz / (prescaler * (1 + seg1 +
 * seg2)) equals bitrate EXACTLY (CAN-02e). Every exact bit length is tried with its split moved into the segment
 * limits of the phase; the sample point nearest to sample_point_permille (500..950) over all of them wins, an equal
 * one keeps the longer bit time (smaller prescaler) (2026-12-21, M460-001 propagation). PARAM (out untouched, nothing
 * written): NULL out; phase above 1; tq_hz or bitrate 0; sample_point_permille outside 500..950; no
 * exact solution. On success *actual_bitrate (if not NULL) equals bitrate. */
/* Level: PARAM[r] */
SPL_Status FDCAN_CalcBitTiming(uint32_t tq_hz, uint32_t bitrate, uint32_t sample_point_permille,
                               uint32_t phase, FDCAN_BitTiming *out, uint32_t *actual_bitrate);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_FDCAN_LAYOUT_H */
