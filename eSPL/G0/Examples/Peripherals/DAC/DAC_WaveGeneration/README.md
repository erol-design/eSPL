# DAC_WaveGeneration

## Description

Uses the DAC's built-in wave generator (no table, no DMA): PA4 outputs a full-scale 10 Hz
triangle wave clocked by TIM6 TRGO at 82 kHz. The user button switches between the triangle and
12-bit pseudo-random noise. Shows that wave generation needs the trigger enabled and the channel
disabled while it is configured (TIM6 is stopped around each change: the trigger source is
stopped before `DAC_Disable`). The output buffer is off (`DAC_MODE_EXT_UNBUFFERED`): only the
unbuffered output swings the full 0 .. VREF+ range (the buffered output stays within
0.2 V .. VREF+ - 0.2 V, datasheet).

## Hardware

NUCLEO-G0B1RE. Oscilloscope on PA4 (Arduino A2); the unbuffered output needs a high-impedance
load such as the scope probe. User button B1. Needs a SKU with DAC and TIM6.
DAC channel 2 is not used (its pin PA5 is the LED). Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
DAC_WaveGeneration: PA4, button = triangle / noise
wave: triangle 10 Hz, 0 .. VDDA
wave: noise, 12-bit LFSR at 82 kHz
wave: triangle 10 Hz, 0 .. VDDA
```

Scope: 10.0 Hz triangle 0 .. 3.3 V, or noise over the full range. LED toggles at each switch.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`, `TIM_BaseInit`,
`TIM_SetMasterTrigger`, `TIM_GenerateUpdate`, `TIM_ClearUpdate`, `TIM_Enable`,
`DAC_ChannelConfig`, `DAC_WriteData`, `DAC_Disable`, `DAC_WaveConfig`, `DAC_Enable`.
