/**
 * @file    stm32g0_adc.h
 * @brief   Non-blocking ADC1 driver interface for STM32G0.
 * @license SPDX-License-Identifier: MIT
 *
 * @details Implements the G0 ADC model: one ADC, CHSELR mask or ordered sequence,
 *          two sampling times, and the CCRDY channel-configuration handshake.
 * Usage: enable the regulator, wait tADCVREG_STUP, calibrate, configure while
 * disabled, enable and poll readiness, then start and read or use DMA.
 *
 * Contract:
 *   - Blocking   : None; the caller owns all polling bounds and timeouts
 *   - Reentrancy : Not reentrant; the caller serializes access to ADC1
 *   - ISR-Safe   : Query and flag APIs when ADC1 access is serialized by the caller
 *   - Prereq     : ADC bus/kernel clocks, analog GPIO, regulator/sensor delays, and any
 *                  trigger or DMA channel are configured by the caller
 *
 * @see Docs/v0.5_ADC_CONTRACT.md
 * @see Docs/v0.11_TIME_ANALOG_SYSTEM.md
 */
#ifndef STM32G0_ADC_H
#define STM32G0_ADC_H
#include <stdint.h>
#include "stm32g0xx.h"
#include "stm32g0_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ADC_CFGR2.CKMODE (RM0444 15.12.5): raw G0 codes (they differ from G4). */
#define ADC_CLOCK_ASYNC 0U     /* ADCCLK from RCC (RCC_KERNEL_ADC), divided by PRESC */
#define ADC_CLOCK_SYNC_DIV2 1U /* PCLK/2 */
#define ADC_CLOCK_SYNC_DIV4 2U /* PCLK/4 */
#define ADC_CLOCK_SYNC_DIV1 3U /* PCLK: APB prescaler 1 and 50 % duty system clock only */
#define ADC_PRESC_MAX 11U      /* PRESC code 0..11 = /1,/2,/4,/6,/8,/10,/12,/16,/32,/64,/128,/256 */

/* Internal channels (ADC_CCR): VSENSE = channel 12, VREFINT = 13, VBAT/3 = 14 (RM0444 15.3.8).
 * With TSEN = 0 / VBATEN = 0 channel 12 / 14 reads DAC1 OUT1 / OUT2 instead. */
#define ADC_INTERNAL_VREFINT ADC_CCR_VREFEN
#define ADC_INTERNAL_VTS ADC_CCR_TSEN
#define ADC_INTERNAL_VBAT ADC_CCR_VBATEN

#define ADC_RES_12BIT 0U
#define ADC_RES_10BIT 1U
#define ADC_RES_8BIT 2U
#define ADC_RES_6BIT 3U
#define ADC_ALIGN_RIGHT 0U
#define ADC_ALIGN_LEFT 1U
/* ES0487 2.5.6 (documentation, G030..G081 sheets): trigger latency for CKMODE 01 / 10 / 11 is
 * 6.5 / 12.5 / 3.5 PCLK cycles typical, not the datasheet 2.75 / 2.63 / 3 ADC clock cycles. */
#define ADC_EDGE_SOFTWARE 0U /* hardware trigger disabled, ADSTART starts */
#define ADC_EDGE_RISING 1U
#define ADC_EDGE_FALLING 2U
#define ADC_EDGE_BOTH 3U

/* Channel sequencer modes (CFGR1 CHSELRMOD / SCANDIR, RM0444 15.3.8). */
#define ADC_SEQ_FORWARD 0U  /* bit mask, channel 0 -> 18 */
#define ADC_SEQ_BACKWARD 1U /* bit mask, channel 18 -> 0 */
#define ADC_SEQ_ORDERED 2U  /* SQ1..SQ8: up to 8 channels 0..14 in any order */

#define ADC_CHANNEL_MAX 18U
#define ADC_ORDERED_CHANNEL_MAX 14U
#define ADC_CHANNEL_MASK 0x7FFFFUL /* channels 0..18 */

/* ADC_ISR flags that ADC_ClearFlags accepts (W1C). ADRDY (ADC_Enable) and CCRDY (channel
 * configuration handshake) are owned by the driver. */
#define ADC_FLAGS_CLEARABLE                                                                        \
    (ADC_ISR_EOSMP | ADC_ISR_EOC | ADC_ISR_EOS | ADC_ISR_OVR | ADC_ISR_AWD1 | ADC_ISR_AWD2 |       \
     ADC_ISR_AWD3 | ADC_ISR_EOCAL)

typedef struct
{
    uint8_t resolution;        /* ADC_RES_* */
    uint8_t align;             /* ADC_ALIGN_* (ignored by hardware with oversampling) */
    uint8_t continuous;        /* CONT 0/1; 1 not allowed with discontinuous = 1 */
    uint8_t discontinuous;     /* DISCEN 0/1: one channel per trigger */
    uint8_t ext_sel;           /* EXTSEL TRG0..TRG7; must be 0 with ADC_EDGE_SOFTWARE */
    uint8_t ext_edge;          /* ADC_EDGE_* */
    uint8_t overrun_overwrite; /* OVRMOD: 0 keep old DR, 1 overwrite */
} ADC_RegularConfigTypeDef;

typedef struct
{
    uint32_t mask;       /* ADC_SEQ_FORWARD / BACKWARD: non-empty subset of ADC_CHANNEL_MASK */
    uint8_t channels[8]; /* ADC_SEQ_ORDERED: channel 0..14 per rank */
    uint8_t mode;        /* ADC_SEQ_* */
    uint8_t length;      /* ADC_SEQ_ORDERED: 1..8 entries of channels[] */
    uint8_t reserved[2]; /* padding, ignored */
} ADC_ChannelConfigTypeDef;

typedef struct
{
    uint8_t enable;    /* OVSE 0/1 */
    uint8_t ratio;     /* OVSR code 0..7 = 2x..256x */
    uint8_t shift;     /* OVSS 0..8 bits */
    uint8_t triggered; /* TOVS 0/1: one trigger per oversampled conversion */
} ADC_OversamplingTypeDef;

typedef struct
{
    uint16_t low;     /* LT1 0..0xFFF; low bits 0 for RES < 12 bit (RM0444 Table 77) */
    uint16_t high;    /* HT1 0..0xFFF, >= low */
    uint8_t enable;   /* AWD1EN 0/1 */
    uint8_t single;   /* AWD1SGL: 0 all channels, 1 channel only */
    uint8_t channel;  /* AWD1CH 0..18 (used with single = 1) */
    uint8_t reserved; /* padding, ignored */
} ADC_Awd1ConfigTypeDef;

/**
 * @brief Enables the ADC voltage regulator by setting CR.ADVREGEN.
 * @pre The caller enables the ADC bus and kernel clocks.
 * @note Wait tADCVREG_STUP before calibration or ADC_Enable.
 * @retval SPL_OK Regulator enabled or already enabled.
 * @retval SPL_ERR_PARAM Invalid ADC instance [V].
 * @retval SPL_ERR_STATE ADC enabled or a conversion is active [V].
 * @retval SPL_BUSY A hardware command is pending [R].
 */
/* Caller: wait tADCVREG_STUP (datasheet) before ADC_StartCalibration or ADC_Enable. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_PowerRegulator(ADC_TypeDef *adc);
/**
 * @brief Disables the ADC voltage regulator while preserving calibration data.
 * @retval SPL_OK Regulator disabled or already disabled.
 * @retval SPL_ERR_PARAM Invalid ADC instance [V].
 * @retval SPL_ERR_STATE ADC enabled or a conversion is active [V].
 * @retval SPL_BUSY A hardware command is pending [R].
 */
/* Caller: none beyond the file-header duties. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_PowerRegulatorDisable(ADC_TypeDef *adc);
/**
 * @brief Starts single-ended ADC calibration after clearing ISR.EOCAL.
 * @pre ADVREGEN is stable; AUTOFF and DMA are disabled.
 * @note Poll ADC_CalibrationDone with a caller-owned timeout before another ADC command.
 * @retval SPL_OK Calibration command issued.
 * @retval SPL_ERR_PARAM Invalid ADC instance [V].
 * @retval SPL_ERR_STATE Calibration prerequisites are not met [V].
 * @retval SPL_BUSY A hardware command is pending [R].
 */
/* Caller: poll ADC_CalibrationDone with a timeout before any other ADC command. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_StartCalibration(ADC_TypeDef *adc);
/** @brief Reports whether hardware has completed ADC calibration. */
/* Caller: none beyond the file-header duties. */
/* Level: PARAM[F] */
SPL_Status ADC_CalibrationDone(ADC_TypeDef *adc, uint8_t *done);
/**
 * @brief Reads the seven-bit calibration factor after calibration completes.
 * @warning ERRATA ES0548 2.6.6: with VREF+ below 3 V, 0x00 or 0x7F requires the
 *          application correction defined by the errata sheet.
 * @note RM0444 15.3.3 returns the factor minus one; add one before restoring it.
 * @retval SPL_OK Factor written to @p factor.
 * @retval SPL_ERR_PARAM Invalid instance or NULL output [V].
 * @retval SPL_BUSY Calibration is active [R].
 */
/* Caller: add 1 before writing it back (ADC_SetCalibrationFactor); check for 0x00 / 0x7F with
 * VREF+ < 3 V (ES0548 2.6.6). */
/* Level: PARAM[F] BUSY[r] */
SPL_Status ADC_GetCalibrationFactor(ADC_TypeDef *adc, uint8_t *factor);
/**
 * @brief Writes CALFACT while the ADC is enabled and idle.
 * @pre Pass ADC_GetCalibrationFactor() plus one, limited to 0..127.
 * @retval SPL_OK Factor written.
 * @retval SPL_ERR_PARAM Invalid instance or factor [V].
 * @retval SPL_ERR_STATE ADC is disabled or converting [V].
 * @retval SPL_BUSY Calibration or another command is active [R].
 */
/* Caller: pass the value read with ADC_GetCalibrationFactor plus 1. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_SetCalibrationFactor(ADC_TypeDef *adc, uint8_t factor);

/**
 * @brief Configures CFGR2.CKMODE and common CCR.PRESC while ADC1 is disabled.
 * @pre ADC_CLOCK_SYNC_DIV1 requires APB prescaler 1 and a 50 percent duty system clock.
 * @note For an asynchronous clock, the caller selects the ADC kernel source in RCC.
 * @retval SPL_OK Clock fields configured.
 * @retval SPL_ERR_PARAM Invalid instance, clock mode, or prescaler combination [V].
 * @retval SPL_ERR_STATE ADC is enabled or converting [V].
 * @retval SPL_BUSY A hardware command is pending [R].
 */
/* Caller: ADC_CLOCK_SYNC_DIV1 only with APB prescaler 1 and a 50 % duty system clock (not
 * checked); the ASYNC kernel clock source is set in RCC. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_CommonClockConfig(ADC_TypeDef *adc, uint32_t ckmode, uint32_t presc);
/**
 * @brief Sets exactly the requested VREFINT, temperature-sensor, and VBAT channel enables.
 * @pre Wait the datasheet sensor startup time before conversion.
 * @note With TSEN or VBATEN clear, channel 12 or 14 reads the corresponding DAC output.
 * @retval SPL_OK Common channel enables configured.
 * @retval SPL_ERR_PARAM Invalid instance or mask [V].
 * @retval SPL_ERR_STATE A conversion is active [V].
 * @retval SPL_BUSY A stop or calibration command is pending [R].
 */
/* Caller: wait the sensor / VREFINT start-up time (datasheet) before converting; with TSEN /
 * VBATEN = 0 channel 12 / 14 reads the DAC outputs. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_InternalChannelsConfig(ADC_TypeDef *adc, uint32_t mask);

/**
 * @brief Configures regular conversion fields while preserving sequencer, DMA, and AWD1 fields.
 * @pre The caller configures the selected hardware trigger source.
 * @warning ERRATA ES0548 2.6.2/2.6.3: ADC1 must be disabled and an unsafe AWD1
 *          single-channel sequence is rejected.
 * @note AUTOFF and WAIT are cleared; call ADC_LowPowerConfig afterwards when required.
 * @retval SPL_OK Regular conversion configured.
 * @retval SPL_ERR_PARAM Invalid fields or unsafe AWD1 sequence [V].
 * @retval SPL_ERR_STATE ADC active, oversampling overflow, or incompatible thresholds [V].
 * @retval SPL_BUSY A hardware command is pending [R].
 */
/* Caller: call ADC_LowPowerConfig afterwards if AUTOFF / WAIT are used (written 0 here); the
 * hardware trigger selected by ext_sel is configured by the caller. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_RegularConfig(ADC_TypeDef *adc, const ADC_RegularConfigTypeDef *config);
/**
 * @brief Applies channel order through the RM0444 15.3.8 CCRDY handshake.
 * @pre No regular conversion is active.
 * @warning ERRATA ES0548 2.6.3: an unsafe AWD1 single-channel sequence is rejected.
 * @note On SPL_WOULD_BLOCK, poll ADC_ChannelConfigReady and call again with the same
 *       configuration; after SPL_OK, poll readiness before ADC_Start.
 * @retval SPL_OK CHSELR written.
 * @retval SPL_ERR_PARAM Invalid sequence or unsafe watchdog combination [V].
 * @retval SPL_ERR_STATE A mode change requires ADC1 disabled [V].
 * @retval SPL_BUSY A previous channel write or command is pending [R].
 * @retval SPL_WOULD_BLOCK Sequencer mode was written; CHSELR requires a second call [R].
 */
/* Caller: on SPL_WOULD_BLOCK wait for ADC_ChannelConfigReady and call again with the same
 * configuration; after OK wait for ADC_ChannelConfigReady before ADC_Start. */
/* Level: PARAM[F] STATE[F] BUSY[r] WOULD_BLOCK[r] */
SPL_Status ADC_ChannelConfig(ADC_TypeDef *adc, const ADC_ChannelConfigTypeDef *config);
/** @brief Reports the hardware CCRDY state after channel configuration. */
/* Caller: none beyond the file-header duties. */
/* Level: PARAM[F] */
SPL_Status ADC_ChannelConfigReady(ADC_TypeDef *adc, uint8_t *ready);
/**
 * @brief Configures one software-triggered channel in 12-bit forward-mask mode.
 * @pre ADC1 is disabled and not in ordered or backward sequencer mode.
 * @note Poll ADC_ChannelConfigReady before ADC_Start.
 * @retval SPL_OK CFGR1, SMPR, and CHSELR written.
 * @retval SPL_ERR_PARAM Invalid instance, channel, or sample code [V].
 * @retval SPL_ERR_STATE ADC active or incompatible sequencer mode [V].
 * @retval SPL_BUSY A command or prior channel configuration is pending [R].
 */
/* Caller: wait for ADC_ChannelConfigReady before ADC_Start. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_RegularSingleInit(ADC_TypeDef *adc, uint8_t channel, uint8_t sample_code);
/**
 * @brief Configures SMP1, SMP2, and the per-channel SMPSEL assignment.
 * @pre No conversion is active.
 * @warning ERRATA ES0548 2.6.5: 1.5- and 3.5-cycle settings take one extra cycle
 *          on the first conversion.
 * @note Sample codes 0..7 select 1.5, 3.5, 7.5, 12.5, 19.5, 39.5, 79.5, or 160.5 cycles.
 * @retval SPL_OK Sampling fields written.
 * @retval SPL_ERR_PARAM Invalid instance, sample code, or channel mask [V].
 * @retval SPL_ERR_STATE A conversion is active [V].
 * @retval SPL_BUSY A stop or calibration command is pending [R].
 */
/* Caller: 1.5 / 3.5 cycles take one cycle more on the first conversion (ES0548 2.6.5). */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_SamplingConfig(ADC_TypeDef *adc, uint8_t smp1, uint8_t smp2, uint32_t smp2_channels);

/**
 * @brief Enables ADC1 without waiting for ADRDY.
 * @pre The regulator is stable and calibration is inactive.
 * @note Poll ADC_Ready with a caller-owned timeout; with AUTOFF, readiness follows ADEN.
 * @retval SPL_OK Enable issued or ADC1 already enabled.
 * @retval SPL_ERR_PARAM Invalid ADC instance [V].
 * @retval SPL_ERR_STATE Regulator off or calibration active [V].
 * @retval SPL_BUSY Disable or stop command pending [R].
 */
/* Caller: poll ADC_Ready with a timeout before ADC_Start. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_Enable(ADC_TypeDef *adc);
/** @brief Reports ADC readiness, using ADEN when AUTOFF is active and ADRDY otherwise. */
/* Caller: none beyond the file-header duties. */
/* Level: PARAM[F] */
SPL_Status ADC_Ready(ADC_TypeDef *adc, uint8_t *ready);
/**
 * @brief Clears stale completion flags and starts the configured regular conversion.
 * @pre ADC1 is ready, a channel is applied, and external trigger ownership is resolved.
 * @warning Read each result before the next conversion; after SPL_ERR_HW clear OVR with
 *          ADC_ClearErrors.
 * @retval SPL_OK ADSTART command issued.
 * @retval SPL_ERR_PARAM Invalid ADC instance [V].
 * @retval SPL_ERR_STATE ADC not ready, no channel, or incompatible active mode [V].
 * @retval SPL_ERR_HW OVR is set [R].
 * @retval SPL_BUSY A command, channel handshake, or single conversion is active [R].
 */
/* Caller: read every result in time (ADC_TryRead or DMA) to avoid OVR; after SPL_ERR_HW clear
 * OVR with ADC_ClearErrors. */
/* Level: PARAM[F] STATE[F] HW[r] BUSY[r] */
SPL_Status ADC_Start(ADC_TypeDef *adc);
/**
 * @brief Reads DR when EOC is set and otherwise returns without waiting.
 * @warning ERRATA ES0548 2.6.1: read within one conversion time; clearing EOC at
 *          conversion completion can hide an overrun.
 * @retval SPL_OK Conversion value written to @p value.
 * @retval SPL_ERR_PARAM Invalid instance or NULL output [V].
 * @retval SPL_ERR_STATE ADC disabled or no conversion can produce data [V].
 * @retval SPL_ERR_HW OVR is set; clear it with ADC_ClearErrors [R].
 * @retval SPL_WOULD_BLOCK Conversion is still active and EOC is clear [R].
 */
/* Caller: read DR within one conversion time (ES0548 2.6.1); after SPL_ERR_HW clear OVR with
 * ADC_ClearErrors. */
/* Level: PARAM[F] STATE[F] HW[r] WOULD_BLOCK[r] */
SPL_Status ADC_TryRead(ADC_TypeDef *adc, uint16_t *value);
/** @brief Clears the ADC overrun flag with a direct W1C write. */
/* Caller: none beyond the file-header duties. */
/* Level: PARAM[F] */
SPL_Status ADC_ClearErrors(ADC_TypeDef *adc);
/**
 * @brief Enables one-shot or circular ADC DMA requests in CFGR1.
 * @pre Configure the DMAMUX/DMA channel and keep its buffer valid until conversions stop.
 * @note ADC1 must be disabled on STM32G0 before DMAEN or DMACFG changes.
 * @retval SPL_OK DMA request mode configured.
 * @retval SPL_ERR_PARAM Invalid instance or circular value [V].
 * @retval SPL_ERR_STATE ADC enabled or converting [V].
 * @retval SPL_BUSY A hardware command is pending [R].
 */
/* Caller: configure and enable the DMA channel (DMAMUX ADC request) before ADC_Start; keep the
 * buffer valid until conversions are stopped and the DMA channel is disabled. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_EnableDma(ADC_TypeDef *adc, uint8_t circular);
/**
 * @brief Clears ADC DMAEN without stopping the external DMA channel.
 * @pre Stop the DMA channel separately after ADC conversions are stopped.
 * @retval SPL_OK ADC DMA requests disabled.
 * @retval SPL_ERR_PARAM Invalid ADC instance [V].
 * @retval SPL_ERR_STATE ADC enabled or converting [V].
 * @retval SPL_BUSY A hardware command is pending [R].
 */
/* Caller: this only clears DMAEN: stop the DMA channel separately. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_DisableDma(ADC_TypeDef *adc);

/**
 * @brief Configures regular oversampling while preserving CKMODE and LFTRIG.
 * @warning ERRATA ES0548 2.6.4: CFGR2 is written only while ADC1 is disabled.
 * @note Configurations whose result exceeds 16 bits are rejected.
 * @retval SPL_OK Oversampling configured.
 * @retval SPL_ERR_PARAM Invalid fields or result width [V].
 * @retval SPL_ERR_STATE ADC enabled or converting [V].
 * @retval SPL_BUSY A hardware command is pending [R].
 */
/* Caller: none beyond the file-header duties. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_OversamplingConfig(ADC_TypeDef *adc, const ADC_OversamplingTypeDef *config);
/**
 * @brief Configures AWD1 thresholds, enable mode, and optional single-channel selection.
 * @warning ERRATA ES0548 2.6.3: single conversion of a non-first monitored
 *          channel in a multi-channel sequence is rejected.
 * @note Threshold low bits must match the active resolution unless oversampling is enabled.
 * @retval SPL_OK AWD1 configured.
 * @retval SPL_ERR_PARAM Invalid fields, thresholds, or errata-sensitive sequence [V].
 * @retval SPL_ERR_STATE ADC enabled or converting [V].
 * @retval SPL_BUSY A hardware command is pending [R].
 */
/* Caller: none beyond the file-header duties. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_Awd1Config(ADC_TypeDef *adc, const ADC_Awd1ConfigTypeDef *config);
/**
 * @brief Configures analog watchdog 2 or 3 thresholds and channel mask.
 * @pre ADC1 is disabled; a zero channel mask disables the selected watchdog.
 * @note Threshold low bits follow RM0444 Table 77 unless oversampling is enabled.
 * @retval SPL_OK Selected watchdog configured.
 * @retval SPL_ERR_PARAM Invalid index, threshold, or channel mask [V].
 * @retval SPL_ERR_STATE ADC enabled or converting [V].
 * @retval SPL_BUSY A hardware command is pending [R].
 */
/* Caller: none beyond the file-header duties. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_AwdConfig(ADC_TypeDef *adc, uint8_t index, uint16_t low, uint16_t high,
                         uint32_t channels);

/** @brief Reads the raw ADC_ISR image without clearing flags. */
/* Caller: none beyond the file-header duties. */
/* Level: PARAM[F] */
SPL_Status ADC_GetFlags(ADC_TypeDef *adc, uint32_t *flags);
/**
 * @brief Clears a non-empty subset of ADC_FLAGS_CLEARABLE with one W1C store.
 * @warning ERRATA ES0548 2.6.1: read DR instead of clearing EOC while conversions run;
 *          a coincident EOC clear can hide an overrun.
 * @retval SPL_OK Requested flags cleared.
 * @retval SPL_ERR_PARAM Invalid instance, zero mask, or unsupported flag bit [V].
 */
/* Caller: an EOC clear coinciding with a new conversion can hide an overrun (ES0548 2.6.1):
 * read DR rather than clearing EOC. */
/* Level: PARAM[F] */
SPL_Status ADC_ClearFlags(ADC_TypeDef *adc, uint32_t flags);

/**
 * @brief Issues ADSTP when a regular conversion is active; never waits.
 * @note Poll ADC_RegularStopped with a caller-owned timeout, then disable DMA if used.
 * @retval SPL_OK Stop issued, already pending, or no conversion active.
 * @retval SPL_ERR_PARAM Invalid ADC instance [V].
 * @retval SPL_ERR_STATE ADDIS is active [V].
 */
/* Caller: poll ADC_RegularStopped with a timeout; disable the DMA channel afterwards if DMA is
 * used. */
/* Level: PARAM[F] STATE[F] */
SPL_Status ADC_StopRegular(ADC_TypeDef *adc);
/** @brief Reports whether ADSTART and ADSTP are both clear. */
/* Caller: none beyond the file-header duties. */
/* Level: PARAM[F] */
SPL_Status ADC_RegularStopped(ADC_TypeDef *adc, uint8_t *stopped);
/**
 * @brief Issues ADDIS after regular conversion has stopped; never waits.
 * @pre Call ADC_StopRegular and confirm ADC_RegularStopped first.
 * @note Poll ADC_Disabled with a caller-owned timeout.
 * @retval SPL_OK Disable issued or ADC1 already disabled.
 * @retval SPL_ERR_PARAM Invalid ADC instance [V].
 * @retval SPL_ERR_STATE A conversion is active [V].
 * @retval SPL_BUSY Another hardware command is pending [R].
 */
/* Caller: ADC_StopRegular and ADC_RegularStopped first; then poll ADC_Disabled with a timeout. */
/* Level: PARAM[F] STATE[F] BUSY[r] */
SPL_Status ADC_Disable(ADC_TypeDef *adc);
/** @brief Reports whether ADEN and ADDIS are both clear. */
/* Caller: none beyond the file-header duties. */
/* Level: PARAM[F] */
SPL_Status ADC_Disabled(ADC_TypeDef *adc, uint8_t *disabled);

/**
 * @brief Configures AUTOFF, WAIT, and LFTRIG while ADC1 is disabled.
 * @pre Call after ADC_RegularConfig, which clears AUTOFF and WAIT.
 * @note With WAIT enabled, the next conversion starts only after DR is read.
 * @retval SPL_OK Low-power fields configured.
 * @retval SPL_ERR_PARAM Invalid instance or boolean field [V].
 * @retval SPL_ERR_STATE ADC1 is enabled [V].
 */
/* Caller: call it after ADC_RegularConfig (which writes AUTOFF / WAIT = 0); with WAIT = 1 the
 * next conversion starts only after DR is read. */
/* Level: PARAM[F] STATE[F] */
SPL_Status ADC_LowPowerConfig(ADC_TypeDef *adc, uint8_t auto_off, uint8_t wait, uint8_t lftrig);

#ifdef __cplusplus
}
#endif
#endif /* STM32G0_ADC_H */
