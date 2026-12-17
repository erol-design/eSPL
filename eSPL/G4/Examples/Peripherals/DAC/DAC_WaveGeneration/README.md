# DAC_WaveGeneration

## Description

The DAC's own wave generators on PA4 (DAC1 OUT1, unbuffered for the full 0 .. VREF+ swing), no
table and no DMA. B1 steps through:

- triangle, 10 Hz (TIM6 TRGO 82.05 kHz, amplitude 4095),
- noise, 12-bit LFSR at 82 kHz,
- sawtooth, 20 Hz (G4 sawtooth generator: +1 LSB per TIM6 TRGO, reset by TIM7 TRGO at 20 Hz).

The driver has no wave-generation API (`DAC_ChannelConfig` forces WAVE1 = 0); the example writes
DAC1->CR (WAVE1, MAMP1), DAC1->STR1 and DAC1->STMODR directly, after `DAC_ChannelConfig` and with
the channel disabled. A mode change stops the timers before `DAC_Disable`.

## Hardware

NUCLEO-G431RB. Scope (high-impedance probe) on PA4 (Arduino A2, check UM2505); no resistive load on the
unbuffered output. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
DAC_WaveGeneration: PA4, B1 = triangle / noise / sawtooth
wave: triangle 10 Hz, 0 .. VREF+
wave: noise, 12-bit LFSR at 82 kHz
wave: sawtooth 20 Hz, 0 .. VREF+ (TIM6 increments, TIM7 resets)
```

LD2 toggles on each B1 press.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `RCC_EnablePeriphClock`, `TIM_BaseInit`,
`TIM_SetMasterTrigger`, `TIM_GenerateUpdate`, `TIM_ClearUpdate`, `TIM_Enable`,
`DAC_SetHighFrequencyMode`, `DAC_Disable`, `DAC_ChannelConfig`, `DAC_WriteData`, `DAC_Enable`,
`DAC_Ready`; direct registers DAC1->CR (WAVE1, MAMP1), DAC1->STR1, DAC1->STMODR (no driver API).
