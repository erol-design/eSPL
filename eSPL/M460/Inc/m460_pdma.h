#ifndef M460_PDMA_H
#define M460_PDMA_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* PDMA driver (TRM M463/M467 Rev 1.03 section 6.9, Docs/v0.1_PDMA_CONTRACT.md).
 *
 * The instance list is that of the M467 parts (default M467KJHAN, bench M467HJHAN); a part with
 * one PDMA (M463KGCAE: 16 channels) is not profiled in v0.1 (external review M460-017, WORK_QUEUE
 * Q-017): use only units the part has. Scope: PDMA0 and PDMA1, channels 0..15, basic mode: one
 * block of 1..65536 items, memory to memory (software request) or to / from a peripheral (hardware
 * request), request time-out. Not in v0.1: scatter-gather, stride, repeat.
 *
 * Use: PDMA_ChannelInit once; PDMA_InterruptConfig when wanted; then for every block
 * PDMA_StartTransfer -> PDMA_GetFlags (polled or in the handler) -> PDMA_ClearFlags. The channel
 * stays enabled between blocks. PDMA_StopTransfer ends a running block early; after it the
 * channel needs PDMA_ChannelInit.
 *
 * Caller duties: module clock (CLK_PERIPH_PDMA0 / CLK_PERIPH_PDMA1); the DMA request enable of
 * the peripheral itself, set after PDMA_StartTransfer and cleared before PDMA_StopTransfer,
 * PDMA_ChannelDeInit and PDMA_ChannelInit; NVIC line and handler. Source and destination are
 * memory or registers the PDMA can reach, stay valid and are not touched by the program until a
 * DONE or ABORT flag, or until PDMA_StopTransfer / PDMA_ChannelDeInit returned SPL_OK.
 *
 * Check level: controller, channel, request, width, burst, count, alignment, flag masks and channel
 * state are checked at every level. FULL only (caller duty at FAST): NULL pointers, module clock.
 *
 * Concurrency: PDMA_StartTransfer, PDMA_StopTransfer, PDMA_GetRemaining, PDMA_GetFlags and
 * PDMA_ClearFlags write only registers of their own channel or single-write set / clear bits:
 * safe against other contexts that work on OTHER channels. PDMA_ChannelInit, PDMA_ChannelDeInit,
 * PDMA_InterruptConfig and PDMA_TimeoutConfig read-modify-write registers shared by the channels
 * of a controller: serialise them against each other per controller. Their write of the channel
 * enable register (CHCTL) runs with interrupts masked for a few instructions (PRIMASK restored),
 * so a PDMA_StopTransfer of another channel in an interrupt is not undone. One channel has one
 * owner. */

#define PDMA_CHANNEL_COUNT 16U
#define PDMA_ITEMS_MAX 65536U

/* Item width. Source and destination addresses are multiples of the width. */
#define PDMA_ITEM_8BIT 0U
#define PDMA_ITEM_16BIT 1U
#define PDMA_ITEM_32BIT 2U

/* Memory to memory only: items moved before the controller looks for a channel with higher
 * priority again. A long burst delays the other channels of the controller. */
#define PDMA_BURST_ITEMS_128 0U
#define PDMA_BURST_ITEMS_64 1U
#define PDMA_BURST_ITEMS_32 2U
#define PDMA_BURST_ITEMS_16 3U
#define PDMA_BURST_ITEMS_8 4U
#define PDMA_BURST_ITEMS_4 5U
#define PDMA_BURST_ITEMS_2 6U
#define PDMA_BURST_ITEMS_1 7U

/* Channel flags of PDMA_GetFlags / PDMA_ClearFlags. */
#define PDMA_FLAG_DONE 0x1U    /* block finished (TDSTS) */
#define PDMA_FLAG_ABORT 0x2U   /* bus error on a read or write (ABTSTS) */
#define PDMA_FLAG_ALIGN 0x4U   /* address not aligned to the item width (ALIGN) */
#define PDMA_FLAG_TIMEOUT 0x8U /* no peripheral request within the time-out (INTSTS.REQTOFn) */
#define PDMA_FLAGS_ALL 0xFU

/* Request source (PDMA_REQSELn_m.REQSRCn). PDMA_REQUEST_MEMORY: no peripheral, started by
 * PDMA_StartTransfer itself. 1, 18, 19 and 65 are reserved. I2C2..I2C4 (42, 43, 75..78) and BMC
 * (110..117) are listed by the vendor header only, not by the TRM (Docs/HW_DEFINITIONS.md HW-020):
 * no constant here and PDMA_ChannelInit answers PARAM for them (Q-019). */
#define PDMA_REQUEST_MEMORY 0U
#define PDMA_REQUEST_USB_TX 2U
#define PDMA_REQUEST_USB_RX 3U
#define PDMA_REQUEST_UART0_TX 4U
#define PDMA_REQUEST_UART0_RX 5U
#define PDMA_REQUEST_UART1_TX 6U
#define PDMA_REQUEST_UART1_RX 7U
#define PDMA_REQUEST_UART2_TX 8U
#define PDMA_REQUEST_UART2_RX 9U
#define PDMA_REQUEST_UART3_TX 10U
#define PDMA_REQUEST_UART3_RX 11U
#define PDMA_REQUEST_UART4_TX 12U
#define PDMA_REQUEST_UART4_RX 13U
#define PDMA_REQUEST_UART5_TX 14U
#define PDMA_REQUEST_UART5_RX 15U
#define PDMA_REQUEST_USCI0_TX 16U
#define PDMA_REQUEST_USCI0_RX 17U
#define PDMA_REQUEST_QSPI0_TX 20U
#define PDMA_REQUEST_QSPI0_RX 21U
#define PDMA_REQUEST_SPI0_TX 22U
#define PDMA_REQUEST_SPI0_RX 23U
#define PDMA_REQUEST_SPI1_TX 24U
#define PDMA_REQUEST_SPI1_RX 25U
#define PDMA_REQUEST_SPI2_TX 26U
#define PDMA_REQUEST_SPI2_RX 27U
#define PDMA_REQUEST_SPI3_TX 28U
#define PDMA_REQUEST_SPI3_RX 29U
#define PDMA_REQUEST_QSPI1_TX 30U
#define PDMA_REQUEST_QSPI1_RX 31U
#define PDMA_REQUEST_EPWM0_P1_RX 32U
#define PDMA_REQUEST_EPWM0_P2_RX 33U
#define PDMA_REQUEST_EPWM0_P3_RX 34U
#define PDMA_REQUEST_EPWM1_P1_RX 35U
#define PDMA_REQUEST_EPWM1_P2_RX 36U
#define PDMA_REQUEST_EPWM1_P3_RX 37U
#define PDMA_REQUEST_I2C0_TX 38U
#define PDMA_REQUEST_I2C0_RX 39U
#define PDMA_REQUEST_I2C1_TX 40U
#define PDMA_REQUEST_I2C1_RX 41U
#define PDMA_REQUEST_I2S0_TX 44U
#define PDMA_REQUEST_I2S0_RX 45U
#define PDMA_REQUEST_TMR0 46U
#define PDMA_REQUEST_TMR1 47U
#define PDMA_REQUEST_TMR2 48U
#define PDMA_REQUEST_TMR3 49U
#define PDMA_REQUEST_EADC0_RX 50U
#define PDMA_REQUEST_DAC0_TX 51U
#define PDMA_REQUEST_DAC1_TX 52U
#define PDMA_REQUEST_EPWM0_CH0_TX 53U
#define PDMA_REQUEST_EPWM0_CH1_TX 54U
#define PDMA_REQUEST_EPWM0_CH2_TX 55U
#define PDMA_REQUEST_EPWM0_CH3_TX 56U
#define PDMA_REQUEST_EPWM0_CH4_TX 57U
#define PDMA_REQUEST_EPWM0_CH5_TX 58U
#define PDMA_REQUEST_EPWM1_CH0_TX 59U
#define PDMA_REQUEST_EPWM1_CH1_TX 60U
#define PDMA_REQUEST_EPWM1_CH2_TX 61U
#define PDMA_REQUEST_EPWM1_CH3_TX 62U
#define PDMA_REQUEST_EPWM1_CH4_TX 63U
#define PDMA_REQUEST_EPWM1_CH5_TX 64U
#define PDMA_REQUEST_UART6_TX 66U
#define PDMA_REQUEST_UART6_RX 67U
#define PDMA_REQUEST_UART7_TX 68U
#define PDMA_REQUEST_UART7_RX 69U
#define PDMA_REQUEST_EADC1_RX 70U
#define PDMA_REQUEST_ACMP0 71U
#define PDMA_REQUEST_ACMP1 72U
#define PDMA_REQUEST_PSIO_TX 73U
#define PDMA_REQUEST_PSIO_RX 74U
#define PDMA_REQUEST_I2S1_TX 79U
#define PDMA_REQUEST_I2S1_RX 80U
#define PDMA_REQUEST_EINT0 81U
#define PDMA_REQUEST_EINT1 82U
#define PDMA_REQUEST_EINT2 83U
#define PDMA_REQUEST_EINT3 84U
#define PDMA_REQUEST_EINT4 85U
#define PDMA_REQUEST_EINT5 86U
#define PDMA_REQUEST_EINT6 87U
#define PDMA_REQUEST_EINT7 88U
#define PDMA_REQUEST_UART8_TX 89U
#define PDMA_REQUEST_UART8_RX 90U
#define PDMA_REQUEST_UART9_TX 91U
#define PDMA_REQUEST_UART9_RX 92U
#define PDMA_REQUEST_EADC2_RX 93U
#define PDMA_REQUEST_ACMP2 94U
#define PDMA_REQUEST_ACMP3 95U
#define PDMA_REQUEST_SPI4_TX 96U
#define PDMA_REQUEST_SPI4_RX 97U
#define PDMA_REQUEST_SPI5_TX 98U
#define PDMA_REQUEST_SPI5_RX 99U
#define PDMA_REQUEST_SPI6_TX 100U
#define PDMA_REQUEST_SPI6_RX 101U
#define PDMA_REQUEST_SPI7_TX 102U
#define PDMA_REQUEST_SPI7_RX 103U
#define PDMA_REQUEST_SPI8_TX 104U
#define PDMA_REQUEST_SPI8_RX 105U
#define PDMA_REQUEST_SPI9_TX 106U
#define PDMA_REQUEST_SPI9_RX 107U
#define PDMA_REQUEST_SPI10_TX 108U
#define PDMA_REQUEST_SPI10_RX 109U

typedef struct
{
    uint32_t request;             /* PDMA_REQUEST_* */
    uint8_t itemWidth;            /* PDMA_ITEM_* */
    uint8_t sourceIncrement;      /* 1: next address per item, 0: fixed (peripheral register) */
    uint8_t destinationIncrement; /* 1: next address per item, 0: fixed (peripheral register) */
    uint8_t burst;                /* PDMA_BURST_ITEMS_*; used with PDMA_REQUEST_MEMORY only */
    uint8_t fixedPriority;        /* 1: above every round-robin channel, higher number first */
} PDMA_ChannelInitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg with a memory copy of 32-bit items: both addresses increment, burst of 16 items,
 * round-robin priority.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status PDMA_StructInit(PDMA_ChannelInitTypeDef *cfg);

/* Configures one channel and leaves it enabled and idle. Order: channel off, its interrupt and
 * time-out enables off, descriptor (idle), request source, priority, the four flags of the
 * channel cleared, channel on, read-back. Other channels are not changed.
 * PARAM: pdma is not PDMA0 / PDMA1; channel > 15; cfg is NULL; request reserved or above 117;
 * itemWidth, burst, sourceIncrement, destinationIncrement or fixedPriority out of range; a fixed
 * address with PDMA_REQUEST_MEMORY (not supported by the hardware).
 * STATE: module clock off.
 * BUSY: a block is running or a request is being served on this channel.
 * HW: the configuration does not read back.
 * State on failure: PARAM / STATE / BUSY: nothing written. HW: channel off, PDMA_StartTransfer
 * answers STATE; PDMA_InterruptConfig and PDMA_TimeoutConfig still take settings, without effect
 * on a channel that is off.
 * Recovery: BUSY: PDMA_StopTransfer, then call again.
 * Caller: module clock on; DMA request of the peripheral off; serialise per controller. */
/* Level: PARAM[F,r] STATE[F] HW[r] BUSY[r] */
SPL_Status PDMA_ChannelInit(PDMA_T *pdma, uint32_t channel, const PDMA_ChannelInitTypeDef *cfg);

/* Releases one channel: resets it (CHRST, as PDMA_StopTransfer), then clears its enables, request
 * source, descriptor, priority and flags. Does not wait: while the last item is still moving the
 * result is BUSY.
 * PARAM: pdma is not PDMA0 / PDMA1; channel > 15.
 * STATE: module clock off.
 * BUSY: the channel still serves a request; only the reset was written.
 * State on failure: PARAM / STATE: nothing written. BUSY: channel reset, settings kept.
 * Recovery: BUSY: call again (bounded).
 * Caller: DMA request of the peripheral off first; release the buffers only after SPL_OK;
 * serialise per controller. */
/* Level: PARAM[r] STATE[F] BUSY[r] */
SPL_Status PDMA_ChannelDeInit(PDMA_T *pdma, uint32_t channel);

/* Starts one block of count items. Writes source, destination and, last, the descriptor control
 * word; with PDMA_REQUEST_MEMORY also the software request. With a peripheral request the items
 * move when the peripheral asks for them.
 * PARAM: pdma is not PDMA0 / PDMA1; channel > 15; count is 0 or above 65536; source or
 * destination not aligned to the item width; an incrementing address would pass 0xFFFFFFFF.
 * STATE: module clock off; channel not enabled (no PDMA_ChannelInit, or stopped); a DONE, ABORT
 * or ALIGN flag of the last block is still set (it would be taken for the new block).
 * BUSY: the last block is still running.
 * State on failure: nothing written.
 * Recovery: STATE after a block: read the flags, then PDMA_ClearFlags.
 * Caller: buffers valid and reachable by the PDMA; enable the DMA request of the peripheral after
 * this call. */
/* Level: PARAM[r] STATE[F,r] BUSY[r] */
SPL_Status PDMA_StartTransfer(PDMA_T *pdma, uint32_t channel, uint32_t source, uint32_t destination,
                              uint32_t count);

/* Ends a running block: resets the channel, which also disables it. The items not moved are then
 * reported by PDMA_GetRemaining. Channel already idle: SPL_OK. Does not wait. After a target
 * abort (PDMA_FLAG_ABORT) the request source of the channel is set to PDMA_REQUEST_MEMORY first
 * (TRM PDMA_ABTSTS note 1); the flag stays.
 * PARAM: pdma is not PDMA0 / PDMA1; channel > 15.
 * STATE: module clock off.
 * BUSY: the last item is still moving.
 * HW: the channel did not turn off.
 * State on failure: PARAM / STATE: nothing written. BUSY / HW: channel reset requested.
 * Recovery: BUSY: call again (bounded).
 * Caller: DMA request of the peripheral off first; PDMA_ChannelInit before the next block. */
/* Level: PARAM[r] STATE[F] HW[r] BUSY[r] */
SPL_Status PDMA_StopTransfer(PDMA_T *pdma, uint32_t channel);

/* *count = items of the current or stopped block that were not moved yet; 0 when the block is
 * finished. No side effect.
 * PARAM: pdma is not PDMA0 / PDMA1; channel > 15; count is NULL.
 * STATE: module clock off.
 * Caller: channel configured (after a reset the descriptor is random); the value of a running
 * block is old when it is returned, exact after PDMA_StopTransfer returned SPL_OK. */
/* Level: PARAM[F,r] STATE[F] */
SPL_Status PDMA_GetRemaining(PDMA_T *pdma, uint32_t channel, uint32_t *count);

/* *flags = PDMA_FLAG_* of the channel. No side effect: flags stay set until PDMA_ClearFlags.
 * PARAM: pdma is not PDMA0 / PDMA1; channel > 15; flags is NULL.
 * STATE: module clock off.
 * Caller: handle ABORT and ALIGN; after ABORT the block is not complete: PDMA_StopTransfer, then
 * PDMA_ChannelInit. */
/* Level: PARAM[F,r] STATE[F] */
SPL_Status PDMA_GetFlags(PDMA_T *pdma, uint32_t channel, uint32_t *flags);

/* Clears the given flags of one channel: direct writes of the channel bit (write-1-to-clear
 * registers, flags of other channels are not lost), then a read-back as ordering barrier.
 * PARAM: pdma is not PDMA0 / PDMA1; channel > 15; flags is 0 or has a bit outside
 * PDMA_FLAGS_ALL.
 * STATE: module clock off; PDMA_FLAG_TIMEOUT while the time-out of the channel is on (TRM: turn
 * it off first, PDMA_TimeoutConfig with count 0 also clears the flag).
 * State on failure: nothing written.
 * Caller: clear only the flags that were read and handled. */
/* Level: PARAM[r] STATE[F,r] */
SPL_Status PDMA_ClearFlags(PDMA_T *pdma, uint32_t channel, uint32_t flags);

/* Interrupt of one channel on (1) or off (0): done, abort, alignment and time-out together
 * (PDMA_INTEN and PDMA_TOUTIEN).
 * PARAM: pdma is not PDMA0 / PDMA1; channel > 15; enable > 1.
 * STATE: module clock off.
 * State on failure: nothing written.
 * Caller: NVIC enable / priority of PDMA0_IRQn or PDMA1_IRQn; the handler serves every enabled
 * channel and clears its flags; a flag that is already set interrupts at once; serialise per
 * controller. */
/* Level: PARAM[r] STATE[F] */
SPL_Status PDMA_InterruptConfig(PDMA_T *pdma, uint32_t channel, uint32_t enable);

/* Request time-out of one channel. count 0 turns it off; 1..65535 turns it on with the period
 * count * 2^(8 + prescaler) / HCLK. The counter starts with the first peripheral request and
 * restarts with each one; it keeps running, so PDMA_FLAG_TIMEOUT is set again after every period
 * without a request. It works only while a block is unfinished: no flag after DONE (measured,
 * HW-022). Both forms first turn the time-out off and clear the flag.
 * PARAM: pdma is not PDMA0 / PDMA1; channel > 15; prescaler > 7; count > 65535.
 * STATE: module clock off; count is not 0 on a channel without a peripheral request (it would
 * never fire).
 * State on failure: nothing written.
 * Caller: after PDMA_ChannelInit (which turns the time-out off); serialise per controller. */
/* Level: PARAM[r] STATE[F,r] */
SPL_Status PDMA_TimeoutConfig(PDMA_T *pdma, uint32_t channel, uint32_t prescaler, uint32_t count);

#ifdef __cplusplus
}
#endif

#endif /* M460_PDMA_H */
