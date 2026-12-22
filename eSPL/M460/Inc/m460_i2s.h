#ifndef M460_I2S_H
#define M460_I2S_H
#include <stddef.h>
#include <stdint.h>
#include "m460_device.h"
#include "m460_status.h"

/* I2S / PCM audio interface driver, I2S0 and I2S1 (TRM M463/M467 Rev 1.03 section 6.26,
 * Docs/v0.1_I2S_CONTRACT.md).
 *
 * Bring-up: kernel clock (CLK_KERNEL_I2Sn, not faster than HCLK), module clock, pins,
 * I2S_StructInit, I2S_CalcBitClockDivider, I2S_Init: the clocks run now. Fill the transmit FIFO,
 * then I2S_Start.
 *
 * Words of the two FIFOs (16 levels each, 32 bits):
 *   8 bits    4 samples: L0 in 15..8, R0 in 7..0, L1 in 31..24, R1 in 23..16 (HW-063)
 *   16 bits   2 samples: left (even channel) in 31..16, right (odd channel) in 15..0
 *   24 bits   1 sample in 23..0, left first
 *   32 bits   1 sample, left first
 *   evenLow = 1 swaps the halves (16 bits) and the bytes of a pair (8 bits).
 * Not in v0.1: monaural data, zero-cross detection, 16-bit accesses of the PDMA, left-aligned
 * 24-bit words.
 *
 * Check level: NULL, instance and module clock checks are FULL only; values, masks, "only while
 * off" and the FIFO states are checked at every level. Interrupts: the driver does not touch the
 * NVIC; the caller enables the line. A flag is set with its interrupt off too: a handler looks only
 * at the events it has enabled. Before I2S_Init, and after it failed, I2S_ClearFifos and
 * I2S_SetMute answer STATE like the functions that start something.
 *
 * Concurrency: one context per instance for the functions that write the control register; the
 * transmit and the receive side of the data functions may run in two contexts. */

#define I2S_ROLE_MASTER 0U /* this chip drives BCLK and LRCK */
#define I2S_ROLE_SLAVE 1U

/* Formats. PCM: LRCK is a frame pulse, 2 to 8 channels. */
#define I2S_FRAME_PHILIPS 0U
#define I2S_FRAME_MSB 1U
#define I2S_FRAME_LSB 2U
#define I2S_FRAME_PCM 4U
#define I2S_FRAME_PCM_MSB 5U
#define I2S_FRAME_PCM_LSB 6U

/* Directions. */
#define I2S_DIRECTION_TX (1UL << 1)
#define I2S_DIRECTION_RX (1UL << 2)

/* Flags and interrupts. The threshold flags follow the FIFO level and are not cleared by hand. */
#define I2S_FLAG_RX_UNDERFLOW (1UL << 8) /* a read of an empty FIFO */
#define I2S_FLAG_RX_OVERFLOW (1UL << 9)  /* a received word was lost */
#define I2S_FLAG_RX_THRESHOLD (1UL << 10)
#define I2S_FLAG_TX_UNDERFLOW (1UL << 16) /* no data for a frame */
#define I2S_FLAG_TX_OVERFLOW (1UL << 17)  /* a write into a full FIFO */
#define I2S_FLAG_TX_THRESHOLD (1UL << 18)
#define I2S_FLAG_TX_BUSY (1UL << 21) /* data in the FIFO or in the shift register; no interrupt */
#define I2S_EVENTS_ALL 0x00070700UL
#define I2S_FLAGS_CLEARABLE 0x00030300UL

typedef struct
{
    uint32_t role;            /* I2S_ROLE_* */
    uint32_t format;          /* I2S_FRAME_* */
    uint32_t dataBits;        /* 8, 16, 24, 32 bits of a sample */
    uint32_t channelBits;     /* 8, 16, 24, 32 bit clocks of a channel, not below dataBits */
    uint32_t channels;        /* 2; with PCM also 4, 6, 8 (then dataBits from 16 on) */
    uint32_t evenLow;         /* 1: samples swapped within the word, 8 and 16 bits only */
    uint32_t longSync;        /* 1: PCM frame pulse of one channel, 0: one bit clock; master only */
    uint32_t bitClockDivider; /* BCLK = kernel clock / divider, even, 2..1024 (the range of the
                                 vendor header; the manual has one bit more). Written in both roles;
                                 a slave takes BCLK from its master and the chip does not use the
                                 divider (TRM I2S_CLKDIV.BCLKDIV) */
    uint32_t mainClockDivider; /* 0: no MCLK; 1; even 2..126: MCLK = kernel clock / divider */
    uint32_t txThreshold;      /* 0..15: TX_THRESHOLD with this number of words or fewer */
    uint32_t rxThreshold;      /* 0..15: RX_THRESHOLD with more words than this */
    uint32_t interrupts;       /* I2S_FLAG_* of I2S_EVENTS_ALL */
} I2S_InitTypeDef;

#ifdef __cplusplus
extern "C"
{
#endif

/* Fills cfg: master, Philips format, 16 bits in 16-bit channels, stereo, left sample high, divider
 * 1024, no MCLK, thresholds 8 and 7, no interrupt.
 * PARAM: cfg is NULL.
 * Caller: none */
/* Level: PARAM[F] */
SPL_Status I2S_StructInit(I2S_InitTypeDef *cfg);

/* Nearest divider for a sample rate: *divider = kernelHz / (sampleHz * frameBits), even, 2..1024;
 * *actualHz = the rate it gives. frameBits = channels * channelBits.
 * PARAM: divider or actualHz is NULL (FULL); sampleHz is 0, frameBits is not 16..256, the divider
 * would be out of range, or the rate would differ by more than one part in 8. Nothing is written.
 * Caller: kernelHz is the real kernel clock; judge the difference of *actualHz. */
/* Level: PARAM[F,r] */
SPL_Status I2S_CalcBitClockDivider(uint32_t kernelHz, uint32_t sampleHz, uint32_t frameBits,
                                   uint32_t *divider, uint32_t *actualHz);

/* Configures and enables a disabled interface: a master drives BCLK, LRCK and MCLK from now on, no
 * data moves before I2S_Start. Both FIFOs empty, flags cleared, PDMA requests off.
 * PARAM: i2s is not I2S0 or I2S1, cfg is NULL (FULL); a value or a combination is not allowed.
 * STATE: the module clock is off (FULL); the interface is enabled.
 * HW: a register does not read back.
 * State on failure: PARAM and STATE write nothing. HW: as after I2S_Disable: I2S_Start,
 * I2S_ClearFifos, I2S_WriteWord, I2S_EnableDma and I2S_SetMute answer STATE until I2S_Init
 * succeeds.
 * Caller: kernel clock selected and on; pins set; a slave needs a kernel clock too. */
/* Level: PARAM[F,r] STATE[r] HW[r] */
SPL_Status I2S_Init(I2S_T *i2s, const I2S_InitTypeDef *cfg);

/* Switches everything off at once, also in the middle of a frame; interrupts and requests too.
 * PARAM: i2s is not I2S0 or I2S1 (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: for a clean end wait until TX_BUSY is 0 first. */
/* Level: - */
SPL_Status I2S_Disable(I2S_T *i2s);

/* Starts the given directions.
 * PARAM: i2s is not I2S0 or I2S1 (FULL); directions is 0 or has other bits.
 * STATE: the module clock is off (FULL); the interface is disabled.
 * Caller: words for the first frames are in the transmit FIFO, or TX_UNDERFLOW comes at once. The
 * first frame after the start is empty (HW-050). */
/* Level: PARAM[r] STATE[r] */
SPL_Status I2S_Start(I2S_T *i2s, uint32_t directions);

/* Stops the given directions; the clocks go on, the FIFOs keep their words.
 * PARAM: i2s is not I2S0 or I2S1 (FULL); directions is 0 or has other bits.
 * STATE: the module clock is off (FULL).
 * Caller: words that stay would begin the next start in the middle of a frame: I2S_ClearFifos. */
/* Level: PARAM[r] */
SPL_Status I2S_Stop(I2S_T *i2s, uint32_t directions);

/* Empties the FIFOs of the given directions.
 * PARAM: i2s is not I2S0 or I2S1 (FULL); directions is 0 or has other bits.
 * STATE: the module clock is off (FULL); the interface is disabled; one of the directions is
 * running.
 * Caller: the PDMA channel of the direction is stopped. */
/* Level: PARAM[r] STATE[r] */
SPL_Status I2S_ClearFifos(I2S_T *i2s, uint32_t directions);

/* Puts one word into the transmit FIFO.
 * PARAM: i2s is not I2S0 or I2S1 (FULL).
 * STATE: the module clock is off (FULL); the interface is disabled.
 * WOULD_BLOCK: the FIFO is full, nothing is written.
 * Caller: whole frames: an odd number of 24- or 32-bit words swaps the channels. */
/* Level: STATE[r] WOULD_BLOCK[r] */
SPL_Status I2S_WriteWord(I2S_T *i2s, uint32_t word);

/* Takes one word from the receive FIFO.
 * PARAM: i2s is not I2S0 or I2S1, word is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * WOULD_BLOCK: the FIFO is empty, *word is not changed.
 * Caller: after RX_OVERFLOW a word is missing and the channels of 24- and 32-bit data can be
 * swapped: stop, clear, start again. */
/* Level: PARAM[F] WOULD_BLOCK[r] */
SPL_Status I2S_ReadWord(I2S_T *i2s, uint32_t *word);

/* PDMA requests of the given directions on: PDMA_REQUEST_I2Sn_TX / _RX, 32-bit items, single.
 * PARAM: i2s is not I2S0 or I2S1 (FULL); directions is 0 or has other bits.
 * STATE: the module clock is off (FULL); the interface is disabled.
 * Caller: the PDMA channel is running before this call. */
/* Level: PARAM[r] STATE[r] */
SPL_Status I2S_EnableDma(I2S_T *i2s, uint32_t directions);

/* PDMA requests of the given directions off.
 * PARAM: i2s is not I2S0 or I2S1 (FULL); directions is 0 or has other bits.
 * STATE: the module clock is off (FULL).
 * Caller: stop the PDMA channel after this call. */
/* Level: PARAM[r] */
SPL_Status I2S_DisableDma(I2S_T *i2s, uint32_t directions);

/* muted 1: zeros go out instead of the data, which are still taken from the FIFO; 0: the data.
 * PARAM: i2s is not I2S0 or I2S1 (FULL); muted above 1.
 * STATE: the module clock is off (FULL); the interface is disabled.
 * Caller: the change is not aligned to a frame. */
/* Level: PARAM[r] STATE[r] */
SPL_Status I2S_SetMute(I2S_T *i2s, uint32_t muted);

/* *flags = I2S_FLAG_*; *txWords and *rxWords = words in the FIFOs. No side effect.
 * PARAM: i2s is not I2S0 or I2S1, a pointer is NULL (FULL).
 * STATE: the module clock is off (FULL).
 * Caller: handlers I2S0_IRQHandler, I2S1_IRQHandler. */
/* Level: PARAM[F] */
SPL_Status I2S_ReadStatus(I2S_T *i2s, uint32_t *flags, uint32_t *txWords, uint32_t *rxWords);

/* Clears flags of I2S_FLAGS_CLEARABLE.
 * PARAM: i2s is not I2S0 or I2S1 (FULL); flags has none of them or an unknown bit. The threshold
 * and busy flags are ignored: the result of I2S_ReadStatus may be given back as it is.
 * STATE: the module clock is off (FULL).
 * Caller: a threshold interrupt ends when the FIFO is served, not here. */
/* Level: PARAM[r] */
SPL_Status I2S_ClearFlags(I2S_T *i2s, uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* M460_I2S_H */
