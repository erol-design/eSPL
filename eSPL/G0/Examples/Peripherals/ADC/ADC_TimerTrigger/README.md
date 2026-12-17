# ADC_TimerTrigger

## Description

TIM3 TRGO starts one conversion of PA0 every millisecond (1 kHz sample rate, set by the timer,
not by software). Each conversion is oversampled 4x in hardware. DMA1 channel 1 fills a circular
buffer of 1000 samples; the half-transfer and transfer-complete interrupts hand each finished
half (500 samples, 0.5 s) to the main loop, which prints min / mean / max while the DMA fills the
other half. A half not consumed in time stops the program in `Ex_Fatal`.

## Hardware

NUCLEO-G0B1RE. Signal 0..3.3 V on PA0 (Arduino A0), e.g. a potentiometer or a function
generator (below 500 Hz for a meaningful min / max). Console: ST-LINK virtual COM port, 115200
8N1. Millivolts assume VDDA = 3.3 V.

## Expected result

```
ADC_TimerTrigger: PA0 at 1 kHz (TIM3 TRGO), 4x oversampling, DMA halves
block 1: min 1642 mean 1650 max 1657 mV (500 samples)
block 2: min 1643 mean 1650 max 1656 mV (500 samples)
...
```

Two lines per second; LED toggles with each block.

## Driver calls

`RCC_EnablePeriphClock`, `TIM_BaseInit`, `TIM_SetMasterTrigger`, `TIM_GenerateUpdate`,
`TIM_ClearUpdate`, `TIM_Enable`, `DMA_Init`, `DMAMUX_SetRequest`, `DMA_Interrupts`, `DMA_Enable`,
`DMA_Flags`, `DMA_ClearFlags`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`,
`RCC_GpioClockEnable`, `GPIO_Init`, `ADC_CommonClockConfig`, `ADC_PowerRegulator`,
`ADC_StartCalibration`,
`ADC_CalibrationDone`, `ADC_RegularConfig`, `ADC_OversamplingConfig`, `ADC_ChannelConfig`,
`ADC_ChannelConfigReady`, `ADC_SamplingConfig`, `ADC_EnableDma`, `ADC_Enable`, `ADC_Ready`,
`ADC_Start`.
