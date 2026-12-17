# TIM_OnePulse

## Description

TIM2 in one-pulse mode: each press of B1 starts the counter in software; 100 ms later TIM2 CH1
(PA5, LED LD2) goes high for exactly 500 ms (PWM mode 2, CCR1 100, ARR 599 at a 1 kHz counter),
then the hardware stops the counter. A press while a pulse runs is reported (`TIM_Enable`
returns `SPL_BUSY`) and not merged into the running pulse.

## Hardware

NUCLEO-G431RB, no wiring (LD2 shows the pulse; scope on PA5 optional, connector label D13: check UM2505). Console:
ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
TIM_OnePulse: press B1 -> 500 ms pulse on PA5 (LD2) after 100 ms
pulse 1
pulse 2
pulse still running, press ignored
pulse 3
```

## Driver calls

`RCC_GetClocks`, `RCC_EnablePeriphClock`, `GPIO_StructInit`, `GPIO_Init`, `TIM_BaseInit`,
`TIM_CounterInit`, `TIM_OutputCompareInit`, `TIM_GenerateUpdate`, `TIM_ChannelEnable`,
`TIM_Enable`, `GPIO_Read` (in `Ex_ButtonPressed`).
