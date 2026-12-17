# DMAMUX_RequestGenerator

## Description

LD2 breathes without the CPU: LPTIM1 runs a 20 Hz PWM (PCLK 16 MHz / 128, ARR 6249)
whose internal output `lptim_out` is trigger input 20 of DMAMUX request generator 0. Each rising
edge issues one DMA request; DMA1 channel 1 (request 1 = generator 0) copies the next of 40
brightness values into TIM2_CCR1, the PWM duty of LD2 (PA5 = TIM2_CH1, AF1, 1 kHz). The table
is read circularly, one breath every 2 s; the main loop counts finished rounds and checks the
generator overrun flag.

On STM32G4 the request generator has no timer trigger inputs (RM0440 Table 94: EXTI lines 0..15,
the four DMAMUX channel events and LPTIM1_OUT), so LPTIM1 is the periodic trigger.

The eSPL G4 DMAMUX driver does not implement the request generator: `RGCR`, `RGSR` and `RGCFR`
are written directly (CMSIS names), GNBREQ only with GE = 0, GE set last. ES0431 2.4.2 / 2.4.3:
the overrun flag can be missed, it is a hint only.

On a SKU without TIM2 or LPTIM1 it prints
`DMAMUX_RequestGenerator: needs a SKU with TIM2 and LPTIM1 (NUCLEO-G431RB)`.

## Hardware

NUCLEO-G431RB, no wiring (LD2 on PA5). Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
DMAMUX_RequestGenerator: LPTIM1_OUT -> generator 0 -> DMA -> TIM2_CCR1 (LD2)
breaths: 1, table position 0
breaths: 2, table position 0
breaths: 3, table position 0
```

LD2 fades in and out once every 2 s. The first rising edge of `lptim_out` comes when the counter
exceeds CMP (3125 counts = 25 ms after `LPTIM_Start`, RM0440 33.4.9 PWM mode), then one every
50 ms: the 40th DMA transfer (TC, table round done, CNDTR reloaded to 40) happens at 1975 ms,
25 ms before the first print. The print period and the breath period come from the same HSI16
clock, so this 25 ms phase stays and every line shows position 0 with one breath more.

## Driver calls

`GPIO_StructInit`, `GPIO_Init`, `RCC_EnablePeriphClock`, `RCC_SetKernelClock`, `TIM_BaseInit`,
`TIM_OutputCompareInit`, `TIM_GenerateUpdate`, `TIM_ChannelEnable`, `TIM_Enable`, `LPTIM_Init`,
`LPTIM_Enable`, `LPTIM_SetAutoReload`, `LPTIM_SetCompare`, `LPTIM_SyncStatus`, `LPTIM_Start`,
`DMA_Init`, `DMAMUX_SetRequest`, `DMA_ClearFlags`, `DMA_Enable`, `DMA_Flags`, `DMA_Remaining`.
Direct (no driver API): `DMAMUX1_RequestGenerator0->RGCR`, `DMAMUX1_RequestGenStatus->RGSR` /
`RGCFR`.
