# RCC_ClockSwitch

## Description

Switches SYSCLK between HSI16 / 1, HSI16 / 4, the PLL at 64 MHz and LSI (32 kHz), and returns to
HSI16 after each step. Shows the flash latency order (raise before a rise, lower after a drop),
the bounded poll of the switch status, and that SystemCoreClock, the SysTick reload and the
console baud rate are the application's to update. The console USART2 is moved to the HSI16
kernel clock so it keeps working at 32 kHz SYSCLK; the 1 ms SysTick is stopped during the LSI
step. On SKUs without a USART2 kernel clock selector (G030/G031/G041/G05x/G061) the LSI step is
skipped.

MCO output is not shown: the eSPL G0 RCC driver does not support MCO.

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
RCC_ClockSwitch: HSI16 -> HSI16/4 -> PLL 64 MHz -> LSI
console USART2 now on the HSI16 kernel clock
HSI16 / 1: HSISYS, SYSCLK 16000000 Hz, SystemCoreClock 16000000 Hz, latency 0 WS
HSI16 / 4: HSISYS, SYSCLK 4000000 Hz, SystemCoreClock 4000000 Hz, latency 0 WS
PLLR     : PLLR, SYSCLK 64000000 Hz, SystemCoreClock 64000000 Hz, latency 2 WS
LSI      : LSI, SYSCLK 32000 Hz, SystemCoreClock 32000 Hz, latency 0 WS
  (SysTick stopped, LED toggles from a busy loop)
HSI16 / 1: HSISYS, SYSCLK 16000000 Hz, SystemCoreClock 16000000 Hz, latency 0 WS
next round in 10 s
```

LED: three blinks at the same rate after the HSI16 / 4 and PLL steps (the tick was
recomputed), three slow toggles at LSI.

## Driver calls

`RCC_EnablePeriphClock`, `RCC_SetKernelClock`, `USART_Disable`, `RCC_SetHsiDiv`,
`RCC_DisablePll`, `RCC_ConfigPll`, `RCC_EnablePll`, `RCC_GetPllReady`, `RCC_StartOsc`,
`RCC_GetOscReady`, `RCC_StopOsc`, `RCC_SetSysclkSource`, `RCC_GetSysclkSource`, `RCC_GetClocks`,
`FLASH_CalcLatency`, `FLASH_SetLatency`, `FLASH_GetLatency`, `NVIC_SysTickStop`,
`NVIC_SysTickConfig`.
