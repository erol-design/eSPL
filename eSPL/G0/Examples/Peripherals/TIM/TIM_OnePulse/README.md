# TIM_OnePulse

## Description

Each press of the user button B1 starts one pulse on TIM2 CH1 (PA5 = LED LD4) in one-pulse mode:
100 ms delay, then 500 ms high, then the timer stops by itself. A press while the pulse is still
running is refused by `TIM_Enable` with `SPL_BUSY` and reported on the console.

## Hardware

NUCLEO-G0B1RE, no wiring (the pulse drives LD4; a scope on PA5 / Arduino D13 shows the exact
timing). Console: ST-LINK virtual COM port, 115200 8N1. Needs a SKU with TIM2.

## Expected result

```
TIM_OnePulse: press B1 -> 500 ms pulse on PA5 (LD4) after 100 ms
pulse 1
pulse 2
pulse still running, press ignored
```

LED: lights for 500 ms, 100 ms after each accepted press.

## Driver calls

`RCC_EnablePeriphClock`, `RCC_GetClocks`, `GPIO_Init`, `TIM_BaseInit`, `TIM_CounterInit`,
`TIM_OutputCompareInit`, `TIM_ChannelEnable`, `TIM_GenerateUpdate`, `TIM_Enable`.
