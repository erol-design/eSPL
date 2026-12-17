# LPTIM_PwmLse

## Description

LPTIM1, clocked by the 32.768 kHz LSE crystal, outputs a 1024 Hz PWM on PB2 (LPTIM1_OUT,
ARR 31); the duty steps 25 % -> 50 % -> 75 % every 2 s (CMP 23 / 15 / 7: the output is high
for ARR - CMP counts, ES0431 2.9.3 delays both edges by one kernel clock). Shows the LSE start
with backup-domain access, the kernel clock selection before the LPTIM1 clock enable, and the
driver's polling sequence Init -> Enable -> ARR / CMP writes acknowledged by
`LPTIM_SyncStatus` (bounded) -> Start, with preload so that duty changes act at the period end.

## Hardware

NUCLEO-G431RB (LSE crystal X2 fitted). Scope on PB2 (morpho CN10 pin 22: check UM2505). Console: ST-LINK
virtual COM port, 115200 8N1.

## Expected result

```
LPTIM_PwmLse: LPTIM1 PWM on PB2 from the LSE
kernel clock 32768 Hz, PWM 1024 Hz
duty 25 % (CMP 23)
duty 50 % (CMP 15)
duty 75 % (CMP 7)
duty 25 % (CMP 23)
```

Scope: 976.6 us period, high 244 / 488 / 732 us. LD2 toggles at every duty change. A missing
LSE crystal ends in `FATAL status ...` (SPL_ERR_TIMEOUT) after 3 s.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`,
`RCC_SetKernelClock`, `RCC_GetKernelClock`, `RCC_GpioClockEnable`, `GPIO_StructInit`,
`GPIO_Init`, `LPTIM_Init`, `LPTIM_Enable`, `LPTIM_SetAutoReload`, `LPTIM_SyncStatus`,
`LPTIM_SetCompare`, `LPTIM_Start`.
