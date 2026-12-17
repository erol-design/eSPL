# TIM_OutputCompareToggle

## Description

One free-running TIM3 counter (1 MHz) produces four square waves in output compare toggle mode:
after each match the channel's CCR is moved half a period ahead. CH1..CH4 run at 500 Hz, 1 kHz,
2 kHz and 4 kHz. During the first second the matches are counted and compared with the expected
rate; afterwards the waves keep running without console output. The compare flags are polled
(the TIM driver offers no capture / compare interrupt enable).

## Hardware

NUCLEO-G0B1RE. Scope or frequency meter on PA6 (Arduino D12, 500 Hz), PA7 (D11, 1 kHz),
PB0 (D10, 2 kHz) and PB1 (A3, 4 kHz). Console: ST-LINK virtual COM port,
115200 8N1.

## Expected result

```
TIM_OutputCompareToggle: TIM3 CH1..CH4 = 500 Hz, 1 kHz, 2 kHz, 4 kHz
CH1: 1000 toggles in 1 s -> 500 Hz  OK
CH2: 2000 toggles in 1 s -> 1000 Hz  OK
CH3: 4000 toggles in 1 s -> 2000 Hz  OK
CH4: 8000 toggles in 1 s -> 4000 Hz  OK
waves keep running, console quiet
```

LED: slow blink = all rates OK, fast blink = a rate failed.

## Driver calls

`RCC_GpioClockEnable`, `RCC_EnablePeriphClock`, `RCC_GetClocks`, `GPIO_Init`, `TIM_BaseInit`,
`TIM_OutputCompareInit`, `TIM_ChannelEnable`, `TIM_GenerateUpdate`, `TIM_ClearFlags`,
`TIM_Enable`, `TIM_GetFlags`, `TIM_SetCompare`, `TIM_GetCounter`.
