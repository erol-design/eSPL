#ifndef STM32H7_ADC_H
#define STM32H7_ADC_H
/* ADC driver, v0.7 (Docs/v0.7_ADC_CONTRACT.md): ADC1 / ADC2 / ADC3, regular group only (no injected group, no dual mode,
 * no DFSDM mode: contract decision D-2). RM0433 Rev 9 section 25.
 *
 * Caller duties (not checked by the driver): GPIO analog configuration of the pins, the bus clock
 * (RCC_EnablePeriphClock(RCC_PERIPH_ADC12 / RCC_PERIPH_ADC3): the same bit clocks the kernel clock input) and the kernel
 * clock selection (RCC_SetPerKernelSource, RCC_SetAdcKernelSource) or a synchronous CKMODE, NVIC lines (ADC_IRQn = 18 for ADC1
 * and ADC2, ADC3_IRQn = 127) and handlers, DMA channel and buffer (ADC12 is in D2, ADC3 in D3; cache maintenance),
 * serializing all calls of one ADC (task and ISR), and every wait: tADCVREG_STUP, tSTAB, tCAB and the sensor start-up times
 * are datasheet values the driver never waits for. Poll ADC_RegulatorReady / ADC_CalibrationDone / ADC_Ready /
 * ADC_Disabled / ADC_RegularStopped with a time limit of your own.
 *
 * Status codes (METHOD 1.12): PARAM is an argument error (SPL_REQUIRE, FULL only). STATE and BUSY answers that depend on
 * hardware-changed bits (ADEN, ADSTART, ADCAL, ADDIS, ADSTP, LDORDY) are plain returns at every level. BUSY: a command the
 * hardware finishes by itself is pending (ADCAL, ADDIS, ADSTP); STATE: a steady wrong state. ADC_CR is written as
 * (CR read & rw bits) | one command: the rs command bits are never written back and ADVREGEN, DEEPPWD, BOOST, ADCALDIF,
 * ADCALLIN and LINCALRDYWx keep their value. ISR flags are cleared by writing exactly the mask.
 *
 * Silicon: the register model of RM "revision V" (BOOST[1:0], RES codes, LDORDY) is used for every supported revision
 * (SPL_H7_SILICON_REV 0x2001, 0x2003, 0x2007); revision Y is refused at compile time (stm32h7_dbgmcu.h). */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* CCR.CKMODE codes. SYNC_DIVn: adc_sclk / n (RM revision V). */
#define ADC_CLOCK_ASYNC 0U
#define ADC_CLOCK_SYNC_DIV1 1U
#define ADC_CLOCK_SYNC_DIV2 2U
#define ADC_CLOCK_SYNC_DIV4 3U

/* ADC_InternalChannelsConfig mask (ADC3 only). VBAT = channel 17, TSEN = channel 18, VREFINT = channel 19. */
#define ADC_INTERNAL_VBAT 1U
#define ADC_INTERNAL_TSEN 2U
#define ADC_INTERNAL_VREFINT 4U

/* Calibration mode. */
#define ADC_CAL_SINGLE 0U
#define ADC_CAL_DIFF 1U

/* Resolution codes of ADC_RegularConfigTypeDef (0 = 16 bit: a zero structure is the reset configuration). */
#define ADC_RES_16BIT 0U
#define ADC_RES_14BIT 1U
#define ADC_RES_12BIT 2U
#define ADC_RES_10BIT 3U
#define ADC_RES_8BIT 4U

/* ext_edge, dma. */
#define ADC_EDGE_SOFTWARE 0U
#define ADC_EDGE_RISING 1U
#define ADC_EDGE_FALLING 2U
#define ADC_EDGE_BOTH 3U
#define ADC_DMA_NONE 0U
#define ADC_DMA_ONESHOT 1U
#define ADC_DMA_CIRCULAR 2U

/* ISR / IER bits the API uses. */
#define ADC_FLAG_ADRDY (1U << 0U)
#define ADC_FLAG_EOSMP (1U << 1U)
#define ADC_FLAG_EOC (1U << 2U)
#define ADC_FLAG_EOS (1U << 3U)
#define ADC_FLAG_OVR (1U << 4U)
#define ADC_FLAG_AWD1 (1U << 7U)
#define ADC_FLAG_AWD2 (1U << 8U)
#define ADC_FLAG_AWD3 (1U << 9U)
#define ADC_FLAG_LDORDY (1U << 12U) /* read only */
#define ADC_FLAGS_CLEARABLE                                                                        \
    (ADC_FLAG_ADRDY | ADC_FLAG_EOSMP | ADC_FLAG_EOC | ADC_FLAG_EOS | ADC_FLAG_OVR | ADC_FLAG_AWD1 | \
     ADC_FLAG_AWD2 | ADC_FLAG_AWD3)
#define ADC_IT_SOURCES                                                                             \
    (ADC_FLAG_EOSMP | ADC_FLAG_EOC | ADC_FLAG_EOS | ADC_FLAG_OVR | ADC_FLAG_AWD1 | ADC_FLAG_AWD2 |  \
     ADC_FLAG_AWD3) /* ADRDYIE is not offered (decision D-11) */

typedef struct
{
    uint8_t resolution;        /* ADC_RES_* */
    uint8_t power;             /* 0 standard, 1 optimized (14 and 12 bit only) */
    uint8_t continuous;        /* CFGR.CONT 0 / 1 */
    uint8_t disc_count;        /* 0 = off, 1..8 conversions per trigger (DISCEN, DISCNUM) */
    uint8_t ext_edge;          /* ADC_EDGE_* */
    uint8_t ext_sel;           /* EXTSEL 0..31 (event table RM 25.4.18) */
    uint8_t overrun_overwrite; /* CFGR.OVRMOD 0 / 1 */
    uint8_t autodelay;         /* CFGR.AUTDLY 0 / 1 */
    uint8_t dma;               /* ADC_DMA_* (DMNGT 0, 1, 3) */
    uint8_t reserved[3];       /* 0 */
} ADC_RegularConfigTypeDef;

typedef struct
{
    uint8_t enable;        /* ROVSE 0 / 1 */
    uint8_t resumed;       /* ROVSM 0 / 1 */
    uint8_t triggered;     /* TROVS 0 / 1 (needs a trigger for every conversion: no CONT, no software trigger) */
    uint8_t right_shift;   /* OVSS 0..11 */
    uint8_t left_shift;    /* LSHIFT 0..15, written also with enable = 0 */
    uint8_t reserved[3];   /* 0 */
    uint16_t ratio;        /* 2..1024 (OVSR = ratio - 1); ignored with enable = 0 */
    uint16_t reserved2;    /* 0 */
} ADC_OversamplingTypeDef;

typedef struct
{
    uint8_t channel;       /* 0..19 */
    uint8_t signed_sat;    /* OFRy.SSATE 0 / 1 (16 and 8 bit only) */
    uint8_t rshift;        /* RSHIFT 0 / 1 (8 and 16 bit formats; not with signed_sat) */
    uint8_t reserved;      /* 0 */
    uint32_t offset;       /* 26 bit, 0 = offset off; low bits 0 below 16 bit resolution */
} ADC_OffsetTypeDef;

typedef struct
{
    uint8_t enable;        /* AWD1EN 0 / 1 */
    uint8_t single;        /* AWD1SGL 0 / 1 (one channel) */
    uint8_t channel;       /* AWD1CH 0..19 */
    uint8_t reserved;      /* 0 */
    uint32_t low;          /* LTR1, 26 bit */
    uint32_t high;         /* HTR1, 26 bit */
} ADC_Awd1TypeDef;

/* Pure helpers. ADC_DiffNegChannel: for a differential channel ch of adc, the channel k whose pad is its negative input
 * (VINN[ch] = INP pad of channel k, RM Figure 138..140 and p.936), or 0xFFFFFFFF when VINN is VSSA (the channel cannot be
 * differential). ADC_BoostCode: CR.BOOST for an analog clock in Hz (<= 6.25 MHz 0, <= 12.5 MHz 1, <= 25 MHz 2, <= 50 MHz
 * 3), 0xFFFFFFFF above 50 MHz or for 0. */
uint32_t ADC_DiffNegChannel(const ADC_TypeDef *adc, uint32_t ch);
uint32_t ADC_BoostCode(uint32_t analog_hz);

/* Power. ADC_PowerRegulator: DEEPPWD = 0, then ADVREGEN = 1 (two writes); Idle (ADCAL, ADDIS, ADSTP pending: BUSY;
 * ADEN / ADSTART set: STATE). ADC_RegulatorReady: *ready = ISR.LDORDY; UNSUPPORTED on revision X (0x2001: no LDORDY
 * known, HW-183, the caller waits tADCVREG_STUP); the DBGMCU revision status is forwarded. ADC_PowerDown(deep): Idle;
 * deep = 0: ADVREGEN = 0 (calibration kept); deep = 1: DEEPPWD = 1 (ADVREGEN is cleared by hardware, calibration and
 * BOOST content are lost: call ADC_CommonClockConfig and calibrate again). PARAM: NULL, instance, deep above 1. */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_PowerRegulator(ADC_TypeDef *adc);
/* Level: PARAM[F] UNSUPPORTED[r] */
SPL_Status ADC_RegulatorReady(ADC_TypeDef *adc, uint32_t *ready);
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_PowerDown(ADC_TypeDef *adc, uint32_t deep);

/* Calibration. ADC_StartCalibration(mode, linearity): STATE: Idle violated, DEEPPWD = 1, ADVREGEN = 0, the ADC clock
 * invalid (CKMODE = 0 and ADCSEL not per_ck with a ready source: ADCAL would never end), LDORDY = 0 (revisions with
 * LDORDY), a foreign state (JADSTART, JQDIS = 0, DUAL / DAMDF != 0); BUSY: ADCAL / ADDIS / ADSTP pending. ADCALDIF and
 * ADCALLIN are written first, then ADCAL. RM order: SINGLE with linearity 1, then DIFF with linearity 0. The ADC must not
 * be used while ADCAL = 1. ADC_CalibrationDone: *done = (ADCAL == 0).
 * Caller duty (not checked by the driver): calibrate BEFORE ADC_RegularConfig writes dma != NONE (DMNGT != 0) or
 * continuous = 1 / a trigger, and wait for ADC_CalibrationDone = 1; conversion and the ADC DMA request must be off while
 * ADCAL = 1. ADC_StartCalibration checks only ADEN = 0 and Idle, it does not look at DMNGT / CONT / EXTEN (the RM requires
 * only ADEN = 0 and does not relate DMNGT to calibration). To recalibrate (e.g. after ADC_PowerDown(deep = 1)) write
 * ADC_RegularConfig with dma = NONE and continuous = 0 first. */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_StartCalibration(ADC_TypeDef *adc, uint32_t mode, uint32_t linearity);
/* Level: PARAM[F] */
SPL_Status ADC_CalibrationDone(ADC_TypeDef *adc, uint32_t *done);
/* ADC_GetCalibrationFactors: CALFACT_S / CALFACT_D (11 bit); BUSY while ADCAL = 1. ADC_SetCalibrationFactors (0..2047):
 * ADEN = 1, ADDIS = 0, ADSTART = 0 (STATE), applied by hardware at the next conversion start. */
/* Level: PARAM[F] BUSY[r] */
SPL_Status ADC_GetCalibrationFactors(ADC_TypeDef *adc, uint32_t *single, uint32_t *diff);
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_SetCalibrationFactors(ADC_TypeDef *adc, uint32_t single, uint32_t diff);

/* Linearity factor (160 bit = words 1..5 of 30 bit and word 6 of 10 bit), one word per call, the driver never waits. Read:
 * ReadBegin(word) clears LINCALRDYWword (STATE when it is already 0: no linearity calibration, or begun twice), then the
 * caller polls ReadWord until *ready, which reads CALFACT2 (word 6: 10 bit). RM order: words 6 down to 1. Write:
 * WriteWord(word, value) writes CALFACT2 then sets LINCALRDYWword; WordDone polls it. All need ADEN = 1, ADRDY = 1 and
 * ADSTART = 0 (STATE). PARAM: word outside 1..6, value above 0x3FFFFFFF (word 6: 0x3FF). */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_LinearityReadBegin(ADC_TypeDef *adc, uint32_t word);
/* Level: PARAM[F] */
SPL_Status ADC_LinearityReadWord(ADC_TypeDef *adc, uint32_t word, uint32_t *value, uint32_t *ready);
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_LinearityWriteWord(ADC_TypeDef *adc, uint32_t word, uint32_t value);
/* Level: PARAM[F] */
SPL_Status ADC_LinearityWordDone(ADC_TypeDef *adc, uint32_t word, uint32_t *done);

/* Enable / disable. ADC_Enable: STATE: DEEPPWD = 1, ADVREGEN = 0, the ADC clock invalid, LDORDY = 0; BUSY: ADCAL / ADDIS /
 * ADSTP pending; ADEN = 1 already: OK, no write; ADRDY is cleared (write 1), then ADEN is set. ADC_Ready: *ready = ADRDY.
 * ADC_Disable: ADDIS pending OK; ADSTP pending or ADCAL BUSY; ADSTART = 1 STATE (ADC_StopRegular first); ADEN = 0 OK; else
 * ADDIS = 1 (start and poll: ADC_Disabled). ADC_Disabled: *disabled = (ADEN == 0 && ADDIS == 0). Recovery after a forbidden
 * write (RM p.934): ADEN = 0 and ADC_CR clear, in practice an RCC bus reset (RCC_AssertPeriphReset / RCC_ReleasePeriphReset). */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_Enable(ADC_TypeDef *adc);
/* Level: PARAM[F] */
SPL_Status ADC_Ready(ADC_TypeDef *adc, uint32_t *ready);
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_Disable(ADC_TypeDef *adc);
/* Level: PARAM[F] */
SPL_Status ADC_Disabled(ADC_TypeDef *adc, uint32_t *disabled);

/* ADC_CommonClockConfig: CKMODE and PRESC of the block (ADC12_COMMON for ADC1 / ADC2, ADC3_COMMON for ADC3) and CR.BOOST of
 * every ADC of the block (ADC_BoostCode(analog_hz)). analog_hz is the clock at the ANALOG block, not the kernel clock:
 * ASYNC: adc_ker_ck / PRESC / 2, SYNC: adc_sclk / (1, 2, 4) / 2 (revision V, RM Figure 136; HW-184). PRESC code 0..11
 * (/1 2 4 6 8 10 12 16 32 64 128 256), only with ASYNC. PARAM: NULL / instance, ckmode above 3, presc above 11 or non-zero
 * with a synchronous mode, analog_hz 0 or above 50 MHz (the BOOST table bound, not the datasheet limit). STATE: any ADC of
 * the block not Idle, DEEPPWD = 1 of adc (ADC_PowerRegulator first), a foreign state; BUSY: a pending command. BOOST is
 * written and read back (HW) for every ADC of the block that is out of deep power-down; the others get theirs when this API
 * is called for them after ADC_PowerRegulator. */
/* Level: PARAM[F] STATE[r] HW[r] BUSY[r] */
SPL_Status ADC_CommonClockConfig(ADC_TypeDef *adc, uint32_t ckmode, uint32_t presc, uint32_t analog_hz);
/* ADC_InternalChannelsConfig: VBATEN / TSEN / VREFEN of ADC3_COMMON. UNSUPPORTED for ADC1 / ADC2 (HW-185). STATE: ADC3 not
 * Idle. PARAM: mask outside ADC_INTERNAL_*. The caller waits the sensor start-up; VBATEN draws current. */
/* Level: PARAM[F] STATE[r] UNSUPPORTED[r] BUSY[r] */
SPL_Status ADC_InternalChannelsConfig(ADC_TypeDef *adc, uint32_t mask);

/* ADC_RegularConfig: see ADC_RegularConfigTypeDef (a zero structure: 16 bit, single, software trigger, no DMA). PARAM: a
 * field out of range, power with 16 / 10 / 8 bit, continuous with disc_count, ext_sel with a software trigger. STATE:
 * ADSTART = 1, a foreign state, TROVS = 1 with continuous or a software trigger, the new resolution conflicts with an
 * enabled watchdog threshold, an offset or an enabled oversampling (reconfigure those first).
 * Caller duty (not checked by the driver): for a continuous or trigger-repeated scan use dma = ADC_DMA_CIRCULAR
 * (DMNGT = 11) together with a DMA channel in circular mode. dma = ADC_DMA_ONESHOT (DMNGT = 01) with continuous = 1 is not
 * rejected: the DMA stops after the first transfer round and the buffer freezes. With ONESHOT or a normal-mode DMA channel
 * the caller re-arms the DMA channel and the ADC at the end of every round (ADC_StopRegular, ADC_RegularConfig, DMA
 * re-arm, ADC_Start). */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_RegularConfig(ADC_TypeDef *adc, const ADC_RegularConfigTypeDef *cfg);
/* ADC_RegularSequenceConfig: length 1..16, channels 0..19. PCSEL is written first (the channels and the negative partner of
 * every differential one, DIFSEL read), then SQR1..SQR4 in full. STATE: ADSTART = 1, a foreign state, an internal channel of
 * ADC3 (17 VBAT, 18 TSEN, 19 VREFINT) whose CCR bit is clear. Differential channels must be set before (ADC_Set
 * DifferentialChannels needs ADEN = 0; call this API again afterwards). */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_RegularSequenceConfig(ADC_TypeDef *adc, const uint8_t *channels, uint32_t length);
/* ADC_SetSamplingTime: code 0..7 = 1.5 2.5 8.5 16.5 32.5 64.5 387.5 810.5 ADC clock cycles (SMPR1 channels 0..9, SMPR2
 * 10..19). The datasheet gives the minimum per source impedance. STATE: ADSTART = 1, a foreign state. */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_SetSamplingTime(ADC_TypeDef *adc, uint32_t channel, uint32_t code);
/* ADC_SetDifferentialChannels: DIFSEL = mask (full write). Idle needed. PARAM: bit 20 or above, a channel without a
 * negative partner (ADC_DiffNegChannel). The partner pad must not be converted by another ADC at the same time. */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_SetDifferentialChannels(ADC_TypeDef *adc, uint32_t mask);

/* ADC_OversamplingConfig: see ADC_OversamplingTypeDef. PARAM: ratio outside 2..1024, right_shift above 11, left_shift
 * above 15, flags above 1, triggered with resumed = 0 (RM Table 220), result width (resolution + ceil(log2 ratio) -
 * right_shift + left_shift) above 32 bit (derived rule). STATE: ADSTART = 1, a foreign state, RSHIFT / SSATE in use,
 * triggered with CFGR.CONT = 1 or a software trigger. LSHIFT is written in every case. */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_OversamplingConfig(ADC_TypeDef *adc, const ADC_OversamplingTypeDef *cfg);
/* ADC_OffsetConfig(index 1..4): PARAM: index outside 1..4, channel above 19, flags above 1, offset above 26 bit, signed_sat
 * together with rshift. STATE: ADSTART = 1, a foreign state, signed_sat / rshift with a resolution other than 16 / 8 bit or
 * with oversampling on, low offset bits below the resolution not 0, offset above 0xFFFF without oversampling, the channel
 * already used by another OFRy (the RM does not say what happens). */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_OffsetConfig(ADC_TypeDef *adc, uint32_t index, const ADC_OffsetTypeDef *cfg);
/* ADC_Awd1Config / ADC_Awd23Config(which 2 or 3, channel mask 0..0xFFFFF): PARAM: thresholds above 26 bit, low > high, a
 * flag above 1, channel above 19. STATE: ADSTART = 1, a foreign state, below 16 bit resolution (no oversampling) the unused
 * low threshold bits not 0 (with oversampling the 26 bit sum is compared: no such rule). ES0392 2.9.4: with AWDy_OUT wired
 * to a timer use only monitored channels, or only the rising edge. */
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_Awd1Config(ADC_TypeDef *adc, const ADC_Awd1TypeDef *cfg);
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_Awd23Config(ADC_TypeDef *adc, uint32_t which, uint32_t channel_mask, uint32_t low, uint32_t high);

/* ADC_Start: STATE: ADEN = 0 or ADRDY = 0, a foreign state, ADSTART = 1 with CONT = 1 or a trigger, PCSEL missing a channel
 * of the sequence or its differential partner, an internal channel with its CCR bit clear; BUSY: ADCAL / ADDIS / ADSTP
 * pending, ADSTART = 1 in single software mode; ERR_HW: OVR with OVRMOD = 0 (ADC_ClearErrors first). EOC and EOS are
 * cleared, then ADSTART is set. With a trigger OK means armed. ADC_TryRead: *value = DR (one read; it clears EOC). STATE:
 * DMNGT != 0, ADEN = 0, nothing converting and EOC = 0 after a second look; WOULD_BLOCK: converting, EOC = 0; ERR_HW:
 * OVR with OVRMOD = 0. With OVRMOD = 1 OVR is ignored (the supported polling path is single sample, HW-191). The output is
 * untouched on an error. */
/* Level: PARAM[F] STATE[r] HW[r] BUSY[r] */
SPL_Status ADC_Start(ADC_TypeDef *adc);
/* Level: PARAM[F] STATE[r] HW[r] WOULD_BLOCK[r] */
SPL_Status ADC_TryRead(ADC_TypeDef *adc, uint32_t *value);
/* ADC_StopRegular: ADSTART = 0 OK, no write; ADSTP pending OK; ADDIS = 1 STATE; else ADSTP = 1 (the conversion is cut, the
 * partial result dropped, the sequence reset). ADC_RegularStopped: *stopped = (ADSTART == 0 && ADSTP == 0). */
/* Level: PARAM[F] STATE[r] */
SPL_Status ADC_StopRegular(ADC_TypeDef *adc);
/* Level: PARAM[F] */
SPL_Status ADC_RegularStopped(ADC_TypeDef *adc, uint32_t *stopped);

/* ADC_GetFlags: ISR bits 0..10 and 12. ADC_ClearFlags: mask within ADC_FLAGS_CLEARABLE (ADRDY included; LDORDY is read only,
 * the injected flags are PARAM). ADC_ClearErrors = ClearFlags(OVR). ADC_ITConfig: sources within ADC_IT_SOURCES; IER
 * is written only with ADSTART = 0 (and JADSTART = 0 for the watchdogs): an ISR cannot mask its own source while
 * converting, use ADC_StopRegular. */
/* Level: PARAM[F] */
SPL_Status ADC_GetFlags(ADC_TypeDef *adc, uint32_t *flags);
/* Level: PARAM[F] */
SPL_Status ADC_ClearFlags(ADC_TypeDef *adc, uint32_t mask);
/* Level: PARAM[F] */
SPL_Status ADC_ClearErrors(ADC_TypeDef *adc);
/* Level: PARAM[F] STATE[r] BUSY[r] */
SPL_Status ADC_ITConfig(ADC_TypeDef *adc, uint32_t sources, uint32_t enable);

#ifdef __cplusplus
}
#endif

#endif /* STM32H7_ADC_H */
