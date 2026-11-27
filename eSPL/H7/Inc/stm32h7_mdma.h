#ifndef STM32H7_MDMA_H
#define STM32H7_MDMA_H
#include <stddef.h>
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

/* MDMA channels 0..15 (RM0433 Rev 9 section 14, Docs/v0.4_MDMA_CONTRACT.md). MDMA is the master DMA
 * of the D1 domain: the only DMA that reaches ITCM / DTCM (through the CPU AHBS port) and, through
 * its AXI port, AXI SRAM, SRAM1..4, backup SRAM, flash and the D1 / D2 / D3 peripheral buses
 * (RM0433 Table 3; AHB2 peripherals are not reachable). It has no DMAMUX: the hardware request is
 * selected inside the channel (CTBR.TSEL, Table 106 below). No static state, no waits.
 *
 * Channel handle: one of MDMA_Channel0..MDMA_Channel15 (CMSIS); any other pointer is SPL_ERR_PARAM.
 * One interrupt line (MDMA_IRQn) serves all channels: MDMA_GetGlobalFlags tells which channel.
 *
 * Transfer model: one channel runs a list of blocks. blocks[0] is programmed into the channel
 * registers, blocks[1..n-1] become linked-list nodes the driver writes into the caller's node
 * array (n - 1 nodes, 8-byte aligned, AXI-reachable RAM, never TCM) and links in order; the last
 * node has LAR = 0 (the channel ends there, CTCIF set, EN cleared by hardware). Circular lists are
 * not supported. TRGM = ALL needs one TRGM and SWRM value in every block (RM0433 14.3.13).
 *
 * Addresses are uint32_t. Address 0 is a VALID address here: it is the ITCM base, reached through
 * the TCM bus (CTBR.SBUS / DBUS are derived from the address, the caller never selects a bus).
 * NULL pointer arguments stay SPL_ERR_PARAM. RM0433 Rev 9 describes ITCM as
 * 0x0000_0000..0x0000_FFFF (64 KB) only; no other alias exists (ERRATA ES0392 2.3.1: the reserved
 * area above is never addressed because everything above 64 KB is SPL_ERR_PARAM).
 *
 * Caller duties: RCC_PERIPH_MDMA clock; RCC_PERIPH_SRAM1..3 / RCC_PERIPH_BKPRAM clocks for the
 * RAM a buffer touches, and PWR_CR1.DBP for the backup SRAM (RM0433 6.8.1; the driver does not
 * check it); NVIC (MDMA_IRQn); the request source side (a DMA1 / DMA2 stream, QUADSPI,
 * SDMMC1 ... set up by its own module); keeping the blocks and the node array given to
 * MDMA_ChannelStart unchanged until MDMA_ChannelFinish; MDMA_ChannelSwRequest for software
 * triggered blocks.
 *
 * Buffers: every buffer hull in cached RAM (AXI SRAM, SRAM1..3, SRAM4, backup SRAM) is 32-byte
 * aligned with a size that is a multiple of 32, whatever the D-cache state (same rule as DMA1/2 and
 * BDMA). TCM, flash (source only) and peripheral registers carry no such rule. The hull of a block
 * is the whole address range its increments, block repeat updates and data size can touch.
 * Cache maintenance: MDMA_ChannelStart cleans the cached source hulls and the node array and
 * cleans+invalidates the cached destination hulls; MDMA_ChannelFinish invalidates the cached
 * destination hulls (D-cache on only). TCM is not cached.
 *
 * ERRATA ES0392 2.3.1: an MDMA write to a reserved ITCM address can end without a bus error;
 * the address check above keeps every access inside the 64 KB ITCM. */

#ifdef __cplusplus
extern "C"
{
#endif

#define MDMA_CHANNEL_COUNT 16U
#define MDMA_BLOCKS_MAX 16U /* blocks per MDMA_ChannelStart (bounds validation and maintenance) */
#define MDMA_BLOCK_BYTES_MAX 65536U /* BNDT 1..65536 bytes per block */
#define MDMA_REPEAT_MAX 4095U       /* BRC: block repetitions, 0 = a single block */
#define MDMA_BUFFER_BYTES_MAX 128U  /* TLEN + 1: bytes per buffer transfer, 1..128 */
#define MDMA_UPDATE_MAX 65535U      /* SUV / DUV */
#define MDMA_BURST_LOG2_MAX 7U      /* SBURST / DBURST: 0 = single, N = burst of 2^N beats */

typedef enum
{
    MDMA_SIZE_8 = 0U,
    MDMA_SIZE_16 = 1U,
    MDMA_SIZE_32 = 2U,
    MDMA_SIZE_64 = 3U /* not on the TCM bus (RM0433 14.5.6: TEIF) */
} MDMA_Size;

typedef enum
{
    MDMA_INC_FIXED = 0U, /* SINC / DINC = 00 (not on the TCM bus) */
    MDMA_INC_UP = 2U,    /* 10 */
    MDMA_INC_DOWN = 3U   /* 11; the block start address is its highest item */
} MDMA_Inc;

typedef enum
{
    MDMA_TRG_BUFFER = 0U,         /* a request moves one buffer (TLEN + 1 bytes) */
    MDMA_TRG_BLOCK = 1U,          /* a request moves one block */
    MDMA_TRG_REPEATED_BLOCK = 2U, /* a request moves a block and all its repetitions */
    MDMA_TRG_ALL = 3U             /* a request moves the whole list */
} MDMA_TriggerMode;

typedef enum
{
    MDMA_REQ_HARDWARE = 0U, /* SWRM = 0: the request line selected by hw_source */
    MDMA_REQ_SOFTWARE = 1U  /* SWRM = 1: MDMA_ChannelSwRequest */
} MDMA_RequestMode;

typedef enum
{
    MDMA_PAD_RIGHT_ZERO = 0U, /* PAM 00: right aligned, zero padded (default) */
    MDMA_PAD_RIGHT_SIGN = 1U, /* 01: right aligned, sign extended */
    MDMA_PAD_LEFT = 2U        /* 10: left aligned, zero padded (MSB part kept when truncating) */
} MDMA_Pad;

typedef enum
{
    MDMA_PRIO_LOW = 0U,
    MDMA_PRIO_MEDIUM = 1U,
    MDMA_PRIO_HIGH = 2U,
    MDMA_PRIO_VERY_HIGH = 3U
} MDMA_Priority;

/* Channel flags (bit positions of CISR / CIFCR, RM0433 14.5.2). MDMA_FLAG_* is also the irq_mask of
 * MDMA_ChannelConfig (the CCR enable bits sit one bit higher: CCR = flag << 1U). */
#define MDMA_FLAG_TE 0x01U  /* transfer error */
#define MDMA_FLAG_CTC 0x02U /* channel transfer complete (last block done, or suspended) */
#define MDMA_FLAG_BRT 0x04U /* block repeat transfer complete */
#define MDMA_FLAG_BT 0x08U  /* block transfer complete */
#define MDMA_FLAG_TC 0x10U  /* buffer transfer complete */
#define MDMA_FLAG_ALL 0x1FU

/* CESR error status bits (MDMA_ChannelStatus.error), RM0433 14.5.4. */
#define MDMA_ERR_ADDR_MASK 0x07FU  /* TEA: 7 LSB of the failing address (no link error) */
#define MDMA_ERR_WRITE 0x080U      /* TED: the failing access was a write */
#define MDMA_ERR_LINK 0x100U       /* TELD: linked-list node read failed */
#define MDMA_ERR_MASK_WRITE 0x200U /* TEMD: write of the mask data (acknowledge) failed */
#define MDMA_ERR_ALIGN 0x400U      /* ASE: address not aligned with the data size */
#define MDMA_ERR_BLOCK_SIZE 0x800U /* BSE: block size not a multiple of the data size */

/* Hardware request lines, RM0433 Rev 9 Table 106 (CMSIS has no names). 30 and above are
 * SPL_ERR_PARAM. DSI is absent from the H743: 27 and 28 are SPL_ERR_UNSUPPORTED. */
#define MDMA_SRC_DMA1_CH0 0U /* DMA1 stream n transfer complete: 0..7 */
#define MDMA_SRC_DMA1_CH7 7U
#define MDMA_SRC_DMA2_CH0 8U /* DMA2 stream n transfer complete: 8..15 */
#define MDMA_SRC_DMA2_CH7 15U
#define MDMA_SRC_LTDC_LINE 16U
#define MDMA_SRC_JPEG_IFT 17U
#define MDMA_SRC_JPEG_IFNF 18U
#define MDMA_SRC_JPEG_OFT 19U
#define MDMA_SRC_JPEG_OFNE 20U
#define MDMA_SRC_JPEG_EOC 21U
#define MDMA_SRC_QSPI_FT 22U
#define MDMA_SRC_QSPI_TC 23U
#define MDMA_SRC_DMA2D_CTC 24U
#define MDMA_SRC_DMA2D_TC 25U
#define MDMA_SRC_DMA2D_TW 26U
#define MDMA_SRC_DSI_TE 27U
#define MDMA_SRC_DSI_ER 28U
#define MDMA_SRC_SDMMC1_END 29U

/* One block = one linked-list entry (RM0433 14.3.4). A field that does not apply must be 0 (no
 * ignored fields): update values without repeat or with a fixed pointer, hw_source and ack_* with
 * software requests, pad with packing or equal sizes. Padding / packing: with pack = 0 and
 * different sizes each source item is zero / sign extended or truncated into one destination item;
 * with pack = 1 the source bytes are packed / unpacked (little endian, right aligned). */
typedef struct
{
    uint32_t src_addr; /* SAR, aligned to src_size; a fixed pointer reads one item */
    uint32_t dst_addr; /* DAR, aligned to dst_size */
    uint32_t
        block_bytes; /* BNDT 1..65536, a multiple of src_size and dst_size (bytes of the source) */
    uint32_t repeat_count; /* BRC 0..4095: the block runs repeat_count + 1 times */
    uint32_t src_update; /* SUV bytes added (or subtracted) to SAR after each block; 0 with a fixed
                            pointer */
    uint32_t dst_update; /* DUV, same for DAR */
    uint32_t src_update_sub; /* BRSUM 0/1: 1 = subtract */
    uint32_t dst_update_sub; /* BRDUM 0/1 */
    MDMA_Size src_size;      /* SSIZE */
    MDMA_Size dst_size;      /* DSIZE */
    MDMA_Inc src_inc;        /* SINC */
    MDMA_Inc dst_inc;        /* DINC */
    MDMA_Size
        src_inc_size; /* SINCOS: pointer step, >= src_size; MDMA_SIZE_8 with a fixed pointer */
    MDMA_Size dst_inc_size; /* DINCOS */
    uint32_t src_burst;     /* SBURST: 0 = single, N = burst of 2^N beats of src_size */
    uint32_t dst_burst;     /* DBURST */
    uint32_t
        buffer_bytes; /* TLEN + 1: bytes per buffer transfer, 1..128, a multiple of both sizes */
    MDMA_TriggerMode trigger_mode; /* TRGM */
    MDMA_RequestMode request_mode; /* SWRM */
    uint32_t hw_source;            /* TSEL, MDMA_SRC_*; 0 with MDMA_REQ_SOFTWARE */
    uint32_t ack_addr; /* MAR: 4-byte aligned peripheral register written with ack_data when the */
    uint32_t ack_data; /*   request is served (clears a DMA stream request); 0 = off, hardware mode
                          only */
    uint32_t pack;     /* PKE 0/1 */
    MDMA_Pad pad;      /* PAM, MDMA_PAD_RIGHT_ZERO with pack = 1 or equal sizes */
    uint32_t bufferable_write; /* BWM 0/1: destination write non-bufferable (0) or bufferable (1) */
} MDMA_Block;

typedef struct
{
    MDMA_Priority priority;
    uint32_t irq_mask;       /* MDMA_FLAG_* subset: TE | CTC | BRT | BT | TC enables */
    uint32_t swap_bytes;     /* BEX 0/1: needs a destination of 16 bits or more in every block */
    uint32_t swap_halfwords; /* HEX 0/1: destination 32 bits or more */
    uint32_t swap_words;     /* WEX 0/1: destination 64 bits */
} MDMA_ChannelConfig;

/* 8-byte alignment of a node (LAR[2:0] = 0): CMSIS __ALIGNED where the core header provides it. */
#ifdef __ALIGNED
#define MDMA_NODE_ATTR __ALIGNED(8)
#else
#define MDMA_NODE_ATTR __attribute__((aligned(8)))
#endif

/* Linked-list node in memory (RM0433 14.5.6..14.5.14: the register image the channel loads at LAR,
 * offsets +0x00 .. +0x24; the word at +0x1C is not loaded). Filled by the driver only. */
typedef struct
{
    uint32_t ctcr; /* LAR[2:0] must be 0: the node is 8-byte aligned (__ALIGNED(8) below) */
    uint32_t cbndtr;
    uint32_t csar;
    uint32_t cdar;
    uint32_t cbrur;
    uint32_t clar; /* next node address, 0 at the end */
    uint32_t ctbr;
    uint32_t reserved; /* written 0 */
    uint32_t cmar;
    uint32_t cmdr;
} MDMA_NODE_ATTR MDMA_Node;

typedef struct
{
    uint32_t flags;            /* MDMA_FLAG_* of the channel */
    uint32_t request_active;   /* CISR.CRQA */
    uint32_t enabled;          /* CCR.EN */
    uint32_t block_remaining;  /* CBNDTR.BNDT: bytes left in the current block */
    uint32_t repeat_remaining; /* CBNDTR.BRC: repetitions left */
    uint32_t error;            /* CESR, MDMA_ERR_*; meaningful while TE is set */
} MDMA_ChannelStatus;

/* MDMA-1: validate every block (see the contract), cache maintenance (D-cache on), build the nodes,
 * then CTCR, CBNDTR, CSAR, CDAR, CBRUR, CLAR, CTBR, CMAR, CMDR (block 0), CCR (EN = 0), DMB, CCR
 * (EN = 1). nodes: block_count - 1 nodes, NULL when block_count = 1. STATE: clock off, D2 SRAM /
 * backup SRAM clock off, any channel flag set except TE. BUSY: EN = 1 (work in flight; nothing
 * written; provisional, onay bekliyor, code review O-2). ERR_HW: TE set (an unreported
 * transfer error), or the flash size unreadable for a flash source. UNSUPPORTED: DSI request line.
 */
/* Level: PARAM[F] STATE[F,r] UNSUPPORTED[r] HW[r] BUSY[r] */
SPL_Status MDMA_ChannelStart(MDMA_Channel_TypeDef *channel, const MDMA_ChannelConfig *cfg,
                             const MDMA_Block *blocks, uint32_t block_count, MDMA_Node *nodes);
/* MDMA-2: one half-word store of SWRQ (CCR + 2, RM0433 14.5.5 Note), no read-modify-write. STATE:
 * clock off, the channel not in software request mode (CTCR.SWRM). EN = 0 is a result (hardware
 * dropped EN at the end of the transfer or at an error): SPL_ERR_HW when TEIF is set, else
 * SPL_ERR_STATE, every level. BUSY: CRQA = 1 (the previous request is still pending; nothing
 * written). */
/* Level: PARAM[F] STATE[F,r] HW[r] BUSY[r] */
SPL_Status MDMA_ChannelSwRequest(MDMA_Channel_TypeDef *channel);
/* MDMA-3: requests EN = 0. OK = EN reads 0 (the buffer in flight has completed, the channel is
 * ready). SPL_BUSY after the write when EN is still 1 (METHOD 1.3 exception; calling again repeats
 * the write) or when EN reads 0 but neither CTCIF nor TEIF is set yet (RM0433 14.3.15: wait for
 * CTCIF before reprogramming; a repeated call finds EN = 0 and returns OK, so the proof is CTCIF,
 * see MDMA_ChannelGetStatus / MDMA_ChannelFinish; so a retry loop on BUSY is not proof of
 * completion, confirm with MDMA_ChannelFinish, code review D-3). A stopped channel cannot be
 * resumed from MDMA_ChannelStart (reconfigure). */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status MDMA_ChannelStop(MDMA_Channel_TypeDef *channel);
/* MDMA-4: SPL_ERR_HW when TE is set (*st still filled); flags are not cleared. */
/* Level: PARAM[F] STATE[F] HW[r] */
SPL_Status MDMA_ChannelGetStatus(MDMA_Channel_TypeDef *channel, MDMA_ChannelStatus *st);
/* MDMA-5: one write of the requested flags to CIFCR, then CISR read back. flags is a non-zero
 * subset of MDMA_FLAG_ALL. TE also clears the CESR fields. */
/* Level: PARAM[F] STATE[F] */
SPL_Status MDMA_ChannelClearFlags(MDMA_Channel_TypeDef *channel, uint32_t flags);
/* MDMA-6: registers to reset values, channel flags cleared. BUSY when EN = 1 (stop the channel and
 * wait; every level, provisional). */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status MDMA_ChannelDeInit(MDMA_Channel_TypeDef *channel);
/* MDMA-7: before the CPU reads a buffer MDMA wrote: invalidates every cached destination hull
 * (D-cache on). blocks / block_count must be the unchanged structures given to MDMA_ChannelStart.
 * TEIF set: SPL_ERR_HW (a transfer error is not valid data), no cache maintenance, every level;
 * checked before the BUSY rules. Otherwise EN = 1, or EN = 0 with CTCIF not set (the buffer in
 * flight / FIFO flush is not done, or no transfer was started): SPL_BUSY, every level. Flags are
 * not cleared (MDMA_ChannelGetStatus reports TEIF details, MDMA_ChannelClearFlags clears). */
/* Level: PARAM[F] STATE[F] UNSUPPORTED[r] HW[r] BUSY[r] */
SPL_Status MDMA_ChannelFinish(MDMA_Channel_TypeDef *channel, const MDMA_Block *blocks,
                              uint32_t block_count);
/* MDMA-8: *mask = GISR0 (bit n = channel n has an enabled interrupt flag set). For the shared
 * MDMA_IRQn handler. */
/* Level: PARAM[F] STATE[F] */
SPL_Status MDMA_GetGlobalFlags(uint32_t *mask);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_MDMA_H */
