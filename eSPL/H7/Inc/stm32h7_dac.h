#ifndef STM32H7_DAC_H
#define STM32H7_DAC_H
/* DAC driver, v0.7b (Docs/v0.7_DAC_CONTRACT.md): DAC1 (channel 1 = PA4, channel 2 = PA5), 12 bit. No sample-and-hold
 * modes (MODE 4..7 are SPL_ERR_UNSUPPORTED, decision D-2). RM0433 Rev 9 section 26.
 *
 * Caller duties (not checked by the driver): the bus clock (RCC_EnablePeriphClock(RCC_PERIPH_DAC12); with the clock
 * off every write is lost and ChannelConfig still answers SPL_OK), the pin: with MODE 0 / 1 / 2 put PA4 / PA5 in analog
 * mode before DAC_Enable and give them no other function (CCL-2 ANL-08); with MODE 3 (on-chip only) the pin cannot be
 * an output (ES0392 2.2.19), input or analog only. MODE 2 (buffer off) has the converter's own output impedance: only a
 * high impedance load. The waits tWAKEUP, tSETTLING and tTRIM are datasheet values the driver never waits for. The
 * reference VREF+ (VREFBUF or pin). DMA channel / DMAMUX request (dac_ch1_dma = 67, dac_ch2_dma = 68; destination is one
 * of DHR12Rx / DHR12Lx / DHR8Rx or the dual registers; for a dual register both TEN = 1, the same hardware TSEL on both
 * channels and DMAEN on one channel only). With wave generation keep DHR + amplitude <= 4095 (the RM says "no
 * overflow"; on the card the sum above 4095 wraps modulo 4096: DHR 4000 + triangle 4095 went to 0, HW-200). Before Stop / Standby call DAC_Disable.
 *
 * Underrun: DMAUDRx is a level flag. With the interrupt enabled the handler of TIM6_DAC_IRQn (shared with TIM6) must clear
 * it (DAC_ClearFlags: a write of 1, never a read-modify-write of SR) or the vector fires forever. Recovery order:
 * DAC_ClearFlags, stop the DMA stream, DAC_Disable, DAC_ChannelConfig, first DHR write, DAC_Enable, restart the DMA,
 * the trigger source last.
 *
 * Status codes (METHOD 1.12): PARAM is an argument error; UNSUPPORTED (MODE 4..7, TSEL 14 / 15) is a plain return;
 * STATE answers depend on software-written bits (ENx, CENx, TENx, TSELx, DMAENx) and are SPL_REQUIRE (FULL only).
 * DAC_CR, DAC_MCR and DAC_CCR are read-modify-write (the other channel is kept); DAC_SWTRIGR is written with exactly the
 * requested bits; DAC_SR is written with exactly the requested DMAUDRx bit. DAC_ChannelConfig clears DHRx and DORx
 * (ES0392 2.10.1: a data write must precede a MODE write): write data after the config. The DAC_SR_BWST1 CMSIS macro
 * is wrong (0x4001 << 15U) and is not used. */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define DAC_CHANNEL_1 1U
#define DAC_CHANNEL_2 2U

/* DAC_MCR.MODEx normal modes (RM Table 231). */
#define DAC_MODE_EXT_BUFFERED 0U     /* external pin, buffer on */
#define DAC_MODE_EXT_INT_BUFFERED 1U /* external pin + on-chip peripherals, buffer on */
#define DAC_MODE_EXT_UNBUFFERED 2U   /* external pin, buffer off */
#define DAC_MODE_INT_UNBUFFERED 3U   /* on-chip peripherals only, buffer off (pin not an output, ES0392 2.2.19) */

#define DAC_WAVE_NONE 0U
#define DAC_WAVE_NOISE 1U
#define DAC_WAVE_TRIANGLE 2U

#define DAC_ALIGN_12R 0U /* 0..0xFFF */
#define DAC_ALIGN_12L 1U /* 0..0xFFF0, bits 3:0 zero */
#define DAC_ALIGN_8R 2U  /* 0..0xFF */

#define DAC_FLAG_DMAUDR 1U  /* DMA underrun (clearable) */
#define DAC_FLAG_CALFLAG 2U /* CAL_FLAGx (read only) */

    typedef struct
    {
        uint8_t mode;             /* DAC_MODE_*; 4..7 UNSUPPORTED */
        uint8_t trigger_enable;   /* TENx */
        uint8_t trigger_sel;      /* TSELx 0 (software) .. 13; 14 / 15 UNSUPPORTED; needs trigger_enable */
        uint8_t wave;             /* DAC_WAVE_*; needs trigger_enable */
        uint8_t wave_amplitude;   /* MAMPx 0..11 (0..10: 2^(n+1) - 1, 11: 4095); 0 without a wave */
        uint8_t dma_enable;       /* DMAENx; needs trigger_enable and a hardware trigger_sel */
        uint8_t dma_underrun_irq; /* DMAUDRIEx; needs dma_enable; clears an old DMAUDRx first */
    } DAC_ChannelConfigTypeDef;

    /* Channel disabled and not calibrating (STATE otherwise). Clears DHRx / DORx, writes MODE, TEN, TSEL, WAVE, MAMP,
     * DMAEN, DMAUDRIE of that channel; the other channel is untouched. A zero structure is the reset configuration. */
    SPL_Status DAC_ChannelConfig(DAC_TypeDef *dac, uint32_t channel, const DAC_ChannelConfigTypeDef *config);
    /* STATE: calibration enabled (CENx = 1). The channel is usable after tWAKEUP (caller). */
    SPL_Status DAC_Enable(DAC_TypeDef *dac, uint32_t channel);
    SPL_Status DAC_Disable(DAC_TypeDef *dac, uint32_t channel);
    /* Writes the data register (also with ENx = 0). With DMA the first sample is written here before the first trigger. */
    SPL_Status DAC_WriteData(DAC_TypeDef *dac, uint32_t channel, uint32_t align, uint32_t value);
    /* DHR12RD / DHR12LD / DHR8RD: both channels in one write. */
    SPL_Status DAC_WriteDual(DAC_TypeDef *dac, uint32_t align, uint32_t value1, uint32_t value2);
    /* STATE: TENx = 0, TSELx != 0 or DMAENx = 1 (ES0392 2.10.2). */
    SPL_Status DAC_SoftwareTrigger(DAC_TypeDef *dac, uint32_t channel);
    /* Both channels in one SWTRIGR write; the same conditions for both. */
    SPL_Status DAC_SoftwareTriggerDual(DAC_TypeDef *dac);
    SPL_Status DAC_ReadOutput(DAC_TypeDef *dac, uint32_t channel, uint32_t *value);
    /* flags: DAC_FLAG_DMAUDR | DAC_FLAG_CALFLAG. */
    SPL_Status DAC_GetFlags(DAC_TypeDef *dac, uint32_t channel, uint32_t *flags);
    /* mask: DAC_FLAG_DMAUDR only (CAL_FLAG is read only: PARAM). */
    SPL_Status DAC_ClearFlags(DAC_TypeDef *dac, uint32_t channel, uint32_t mask);
    /* enable = 1: STATE without DMAENx; clears DMAUDRx first. */
    SPL_Status DAC_ITConfig(DAC_TypeDef *dac, uint32_t channel, uint32_t enable);
    /* WAVEx = 00 only (resets the LFSR / triangle counter); legal with ENx = 1; STATE with CENx = 1. */
    SPL_Status DAC_WaveReset(DAC_TypeDef *dac, uint32_t channel);

    /* Calibration steps (the driver never waits; tTRIM is the caller's). Begin: STATE with ENx = 1 or an unbuffered MODE
     * (only MODE 0 / 1 calibrate); sets CENx. Loop: DAC_SetTrim(0..31), wait tTRIM, DAC_CalibrationFlag, until the flag
     * is 1; DAC_CalibrationEnd. Save DAC_GetTrim before the loop (an aborted loop leaves OTRIM arbitrary; DAC12RST
     * restores the factory trim). SetTrim: STATE with ENx = 1 (CEN free, so a saved value can be restored). */
    SPL_Status DAC_CalibrationBegin(DAC_TypeDef *dac, uint32_t channel);
    SPL_Status DAC_SetTrim(DAC_TypeDef *dac, uint32_t channel, uint32_t trim);
    SPL_Status DAC_CalibrationFlag(DAC_TypeDef *dac, uint32_t channel, uint32_t *flag); /* STATE: CENx = 0 */
    SPL_Status DAC_CalibrationEnd(DAC_TypeDef *dac, uint32_t channel);
    SPL_Status DAC_GetTrim(DAC_TypeDef *dac, uint32_t channel, uint32_t *trim);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_DAC_H */
