# DAC_DmaSine

## Description

Outputs a 1000 Hz sine wave on PA4: a 32-sample table is moved to DAC1 channel 1 by DMA1
channel 1 (circular), one sample per TIM6 TRGO event at 32 kHz. Amplitude 0.24 .. 3.06 V at
VDDA = VREF+ = 3.3 V, inside the linear range of the output buffer (0.2 V .. VREF+ - 0.2 V,
datasheet). The CPU only checks once a second that no DMA underrun has occurred.

## Hardware

NUCLEO-G0B1RE. Oscilloscope on PA4 (Arduino A2). Needs a SKU with DAC and TIM6 (others print
`DAC_DmaSine: needs a SKU with DAC and TIM6`). Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
DAC_DmaSine: 1000 Hz sine on PA4, 32 samples, TIM6 TRGO 32 kHz, DMA
running 1 s, no underrun
running 2 s, no underrun
...
```

Scope: 1.000 kHz sine, about 2.8 Vpp, 32 visible steps per period. LED toggles every second.

## Driver calls

`RCC_EnablePeriphClock`, `TIM_BaseInit`, `TIM_SetMasterTrigger`, `TIM_GenerateUpdate`,
`TIM_ClearUpdate`, `TIM_Enable`, `DMA_Init`, `DMAMUX_SetRequest`, `DMA_Enable`, `DMA_Flags`,
`RCC_GpioClockEnable`, `GPIO_Init`, `DAC_ChannelConfig`, `DAC_Enable`, `DAC_UnderrunFlag`.
