# LPTIM_StopWakeup

## Description

The MCU waits in Stop 1 mode. LPTIM1, clocked by the LSI, keeps counting in Stop and its
autoreload-match interrupt (EXTI line 29) wakes the MCU about once per second; the LED toggles
and the wake-up count is printed, then the MCU stops again. Shows the register-write order the
driver enforces (ARR only with IER = 0, IER only with the timer disabled) and the console
drain before Stop.

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, 115200 8N1. Run without a debug
session (the debug connection drops in Stop). The interval follows the LSI tolerance
(datasheet: 29.5..34 kHz). Needs a SKU with LPTIM (not the value line G030 / G050 / G070 / G0B0).

## Expected result

```
LPTIM_StopWakeup: Stop 1, LPTIM1 (LSI) wakes the MCU about every second
wake-up 1
wake-up 2
wake-up 3
```

LED toggles at every wake-up.

## Driver calls

`RCC_EnablePeriphClock`, `RCC_StartOsc`, `RCC_GetOscReady`, `RCC_SetKernelClock`, `LPTIM_Init`,
`LPTIM_Enable`, `LPTIM_SetAutoReload`, `LPTIM_SyncStatus`, `LPTIM_Disable`, `LPTIM_ClearFlags`,
`LPTIM_InterruptConfig`, `LPTIM_Start`, `LPTIM_GetFlags`, `EXTI_LineConfig`,
`NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`, `PWR_SetLowPowerMode`,
`USART_Disable`.
