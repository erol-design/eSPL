# RCC_ClockSwitch

## Description

Moves the system clock from HSI16 (16 MHz) to the PLL at 170 MHz (PLL from HSI16: M 4, N 85,
R 2) in Range 1 boost and back, every 10 s. Each step prints SYSCLK, HCLK, the flash wait states
and the passes of a 100 ms busy loop (CPU speed ratio). Shows the documented order of every step:
AHB /2 around the switch, voltage range before a rise, wait states raised before HCLK rises and
lowered after it fell, Range 1 normal set before the wait states are lowered, bounded polls of
VOSF / PLLRDY / SWS, and the SysTick reload recomputed after every HCLK change
(`NVIC_SysTickStop` + `NVIC_SysTickConfig`).

## Hardware

NUCLEO-G431RB, no wiring (no crystal needed: the PLL runs from HSI16). Console: ST-LINK virtual
COM port, 115200 8N1 (LPUART1 on the HSI16 kernel clock, unaffected by the switches).

## Expected result

```
RCC_ClockSwitch: HSI16 16 MHz <-> PLL 170 MHz (Range 1 boost)
HSI16  : HSI16, SYSCLK 16000000 Hz, HCLK 16000000 Hz, 0 WS, loop 177760 / 100 ms
PLL    : PLL, SYSCLK 170000000 Hz, HCLK 170000000 Hz, 4 WS, loop 1888650 / 100 ms
back   : HSI16, SYSCLK 16000000 Hz, HCLK 16000000 Hz, 0 WS, loop 177760 / 100 ms
next round in 10 s
```

The loop counts depend on compiler and check level; their ratio is close to 170 / 16. LD2
toggles at each step.

## Driver calls

`RCC_EnablePeriphClock`, `FLASH_ConfigAccelerator`, `FLASH_CalcLatency`, `FLASH_SetLatency`,
`RCC_SetAhbPrescaler`, `RCC_SetApbPrescalers`, `PWR_StartVoltageScaling`,
`PWR_GetVoltageScalingStatus`, `RCC_ConfigPll`, `RCC_EnablePll`, `RCC_GetPllReady`,
`RCC_DisablePll`, `RCC_SetSysclkSource`, `RCC_GetSysclkSource`, `RCC_GetClocks`,
`NVIC_SysTickStop`, `NVIC_SysTickConfig`; CMSIS `SystemCoreClockUpdate`.
