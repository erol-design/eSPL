# DAC_DmaSine

## Description

A 1 kHz sine wave on PA4 (DAC1 OUT1, buffered). A 32-sample flash table is moved to DHR12R1 by
DMA1 channel 1 (circular, DMAMUX request 6 = DAC1_CH1); each TIM6 TRGO at 32 kHz (TSEL1 = 7)
outputs one sample. Codes 298..3798 keep the buffered output inside 0.2 V .. VREF+ - 0.2 V.
Shows the order DMA -> DAC (DMAEN1) -> timer, `DAC_SetHighFrequencyMode`, the analog pin before
`DAC_Enable`, the bounded `DAC_Ready` poll, and a fatal DMA underrun / transfer error check.

## Hardware

NUCLEO-G431RB. Scope on PA4 (Arduino A2, check UM2505). Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
DAC_DmaSine: 1000 Hz sine on PA4, 32 samples, TIM6 TRGO 32 kHz, DMA
running 1 s, no underrun
running 2 s, no underrun
...
```

Scope: 1.000 kHz sine, about 0.24 V .. 3.01 V with VREF+ = 3.25 V (JP8 [1-2]); LD2 toggles every
second.

## Driver calls

`RCC_EnablePeriphClock`, `TIM_BaseInit`, `TIM_SetMasterTrigger`, `TIM_GenerateUpdate`,
`TIM_ClearUpdate`, `TIM_Enable`, `DMAMUX_SetRequest`, `DMA_Init`, `DMA_Enable`, `DMA_Flags`,
`RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `DAC_SetHighFrequencyMode`,
`DAC_ChannelConfig`, `DAC_Enable`, `DAC_Ready`, `DAC_UnderrunFlag`.
