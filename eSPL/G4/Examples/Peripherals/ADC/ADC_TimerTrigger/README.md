# ADC_TimerTrigger

## Description

TIM3 TRGO (update, 1 kHz) triggers one 4x-oversampled conversion of PA0 per millisecond
(EXTSEL 4 = tim3_trgo, rising edge). DMA1 channel 1 fills a circular 1000-sample buffer; the
half-transfer and transfer-complete interrupts hand each finished 500-sample half to the main
loop, which prints min / mean / max (against a nominal 3300 mV) while the DMA fills the other half.
Shows the trigger order (TIM_GenerateUpdate before the ADC is armed, ADC_Start arms, TIM_Enable
starts), DMA interrupt set-up with stale flags cleared in DMA and NVIC, and a lost block made
fatal instead of silently dropped. Sample 0 of the first block is excluded (ES0431 2.5.9).

## Hardware

NUCLEO-G431RB. Signal 0..VREF+ on PA0 (Arduino A0); an open input reads random values.
Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
ADC_TimerTrigger: PA0 at 1 kHz (TIM3 TRGO), 4x oversampling, DMA halves
block 1: min 1642 mean 1650 max 1657 mV (499 samples)
block 2: min 1643 mean 1650 max 1656 mV (500 samples)
...
```

One line every 500 ms (PA0 at 1.65 V); LD2 toggles with each line.

## Driver calls

`RCC_EnablePeriphClock`, `TIM_BaseInit`, `TIM_SetMasterTrigger`, `TIM_GenerateUpdate`,
`TIM_ClearUpdate`, `TIM_Enable`, `DMAMUX_SetRequest`, `DMA_Init`, `DMA_ClearFlags`,
`DMA_Interrupts`, `DMA_Enable`, `DMA_Flags`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`,
`NVIC_Enable`, `RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `ADC_CommonClockConfig`,
`ADC_PowerRegulator`, `ADC_StartCalibration`, `ADC_CalibrationDone`, `ADC_RegularConfig`,
`ADC_OversamplingConfig`, `ADC_SetSamplingTime`, `ADC_RegularSequenceConfig`, `ADC_EnableDma`,
`ADC_Enable`, `ADC_Ready`, `ADC_Start`, `ADC_GetFlags`.
