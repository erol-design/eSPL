# LPTIM_PwmLse

## Description

LPTIM1 runs from the 32.768 kHz LSE crystal and outputs a 1024 Hz PWM on PA0 (LPTIM1_OUT). The
duty cycle steps 25 % -> 50 % -> 75 % every 2 s; each compare write is acknowledged through
`LPTIM_SyncStatus` before the next one.

## Hardware

NUCLEO-G0B1RE (LSE crystal X2 fitted). Scope on PA0 (Arduino A0). Console: ST-LINK virtual COM
port, 115200 8N1. Needs a SKU with LPTIM (not the value line G030 / G050 / G070 / G0B0).

## Expected result

```
LPTIM_PwmLse: LPTIM1 PWM on PA0 from the LSE
kernel clock 32768 Hz, PWM 1024 Hz
duty 25 %
duty 50 %
duty 75 %
duty 25 %
```

LED toggles at every duty change. A missing LSE crystal ends in `FATAL status 7`.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`,
`RCC_SetKernelClock`, `RCC_GetKernelClock`, `RCC_GpioClockEnable`, `GPIO_Init`, `LPTIM_Init`,
`LPTIM_Enable`, `LPTIM_SetAutoReload`, `LPTIM_SetCompare`, `LPTIM_SyncStatus`, `LPTIM_Start`.
