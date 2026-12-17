# TIM_OutputCompareToggle

## Description

One free-running TIM3 counter (1 MHz, ARR 0xFFFF) produces four square waves: channels 1..4 in
toggle mode, each compare match moves its CCR half a period ahead (modulo 65536). During the
first second the matches are counted and checked against the expected rate (+-4); afterwards the
waves keep running with the console quiet (a console write would delay the CCR updates). The
counter is started right after a SysTick edge so that the 1 s count window and the timer run
have the same length (unaligned, the window could be up to 1 ms = 8 CH4 toggles short).

| Channel | Pin | Half period | Frequency |
|---------|-----|-------------|-----------|
| CH1     | PA6 | 1000 us     | 500 Hz    |
| CH2     | PA7 | 500 us      | 1 kHz     |
| CH3     | PB0 | 250 us      | 2 kHz     |
| CH4     | PB1 | 125 us      | 4 kHz     |

## Hardware

NUCLEO-G431RB, no wiring (scope on PA6, PA7, PB0, PB1 optional; connector labels D12 / D11 / A3
/ CN10 pin 24: check UM2505).
Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
TIM_OutputCompareToggle: TIM3 CH1..CH4 = 500 Hz, 1 kHz, 2 kHz, 4 kHz
CH1: 1000 toggles in 1 s -> 500 Hz  OK
CH2: 2000 toggles in 1 s -> 1000 Hz  OK
CH3: 4000 toggles in 1 s -> 2000 Hz  OK
CH4: 8000 toggles in 1 s -> 4000 Hz  OK
waves keep running, console quiet
```

LD2: slow blink = rates OK, fast blink = a rate failed.

## Driver calls

`RCC_GpioClockEnable`, `RCC_EnablePeriphClock`, `RCC_GetClocks`, `GPIO_StructInit`, `GPIO_Init`,
`TIM_BaseInit`, `TIM_OutputCompareInit`, `TIM_ChannelEnable`, `TIM_GenerateUpdate`,
`TIM_ClearFlags`, `TIM_Enable`, `TIM_GetFlags`, `TIM_SetCompare`, `TIM_GetCounter`.
