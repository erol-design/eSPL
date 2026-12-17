# USART_LpuartLse

## Description

LPUART1 runs on the 32.768 kHz LSE crystal (the clock that keeps running in Stop mode) at
4800 Bd, sends a test line to itself through one wire and checks every character, then echoes
anything it receives. 9600 Bd is not used on purpose: BRR = 256 x 32768 / 9600 = 0x36A lies in
the range ES0548 2.13.1 forbids (TX bit-length jitter) and `USART_InitEx` refuses it. Shows the
backup-domain access before the LSE start, the bounded LSE ready poll, the LPUART1 kernel clock
selection and `RCC_GetUsartKernelClock` feeding `USART_InitEx`.

Needs a SKU with LPUART1 (not on G030 / G050 / G070 / G0B0); there it prints
`USART_LpuartLse: needs a SKU with LPUART1`.

## Hardware

NUCLEO-G0B1RE (LSE crystal X2 fitted), one jumper on the morpho header: PC1 (LPUART1_TX) to
PC0 (LPUART1_RX). Alternative: a 3.3 V USB-serial adapter at 4800 8N1 (adapter RX to PC1,
adapter TX to PC0, GND to GND) for the echo part. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
USART_LpuartLse: LPUART1 on LSE, 4800 Bd, wire PC1 (TX) to PC0 (RX)
LPUART1 kernel clock 32768 Hz
echoed: The quick brown fox jumps over the lazy dog 0123456789
self-test OK
now echoing LPUART1 input (adapter at 4800 8N1)
```

Without the jumper: `self-test FAILED, bad characters: 54`.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`,
`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_SetKernelClock`, `RCC_GetUsartKernelClock`,
`USART_InitEx`, `USART_Enable`, `USART_Ready`, `USART_ErrorFlags`, `USART_ClearErrorFlags`,
`USART_TryWrite`, `USART_TryRead`.
