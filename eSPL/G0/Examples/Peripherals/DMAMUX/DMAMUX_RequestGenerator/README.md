# DMAMUX_RequestGenerator

## Description

The LED breathes without the CPU: TIM14 output compare (20 Hz) triggers DMAMUX request generator
0, each rising edge issues one DMA request, and DMA1 channel 1 copies the next of 40 brightness
values into TIM2_CCR1, the PWM duty of LD4 (PA5 = TIM2_CH1). The table is read circularly, one
breath every 2 s; the main loop only counts finished rounds and checks the generator overrun
flag. Shows the generator configuration with GE = 0, its request id (1 = generator 0) routed like
a peripheral request, the enable order, and a trigger from a timer without its own DMA request.
The target is a timer register because the DMA cannot reach the GPIO ports on STM32G0 (they are
on the Cortex-M0+ IOPORT bus).

Needs a SKU with TIM2 (not on G030 / G050 / G070 / G0B0); there it prints
`DMAMUX_RequestGenerator: needs a SKU with TIM2 (LED PWM)`.

## Hardware

NUCLEO-G0B1RE, no wiring (LD4 on PA5). Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
DMAMUX_RequestGenerator: TIM14_OC -> generator 0 -> DMA -> TIM2_CCR1 (LED)
breaths: 0, table position 39
breaths: 1, table position 39
breaths: 2, table position 39
```

LD4 fades in and out once every 2 s. The print period (2 s from the same 16 MHz clock) equals
the breath period, so the position hardly moves: the first trigger comes 50 ms after TIM14
starts, 39 of 40 steps are done at the first print. The print falls right at a round boundary,
so it can also read `table position 0` with one breath more.

## Driver calls

`GPIO_Init`, `RCC_EnablePeriphClock`, `TIM_BaseInit`, `TIM_OutputCompareInit`,
`TIM_ChannelEnable`, `TIM_GenerateUpdate`, `TIM_Enable`, `DMA_Init`, `DMAMUX_SetRequest`,
`DMA_ClearFlags`, `DMA_Enable`, `DMA_Flags`, `DMA_Remaining`, `DMAMUX_RequestGenConfig`,
`DMAMUX_ClearGenOverrun`, `DMAMUX_RequestGenEnable`, `DMAMUX_GetGenOverrun`.
