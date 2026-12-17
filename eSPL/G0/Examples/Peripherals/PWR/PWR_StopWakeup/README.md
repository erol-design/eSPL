# PWR_StopWakeup

## Description

Enters Stop 1 and wakes up either from the RTC wake-up timer (every 5 s, LSE clock) or from the
user button B1 (EXTI line 13, falling edge). Prints the wake-up source and a counter, stays 1 s
in Run, then enters Stop 1 again. Shows the wake-up path of both sources (RTC -> EXTI line 19 ->
RTC_TAMP_IRQn, PC13 -> EXTI line 13 -> EXTI4_15_IRQn), the caller's part of Stop entry
(console drained with `USART_TxComplete`, SLEEPDEEP + WFI), and why WFI sits in a loop.

## Hardware

NUCLEO-G0B1RE, LSE crystal X2 fitted (default), no wiring. Console: ST-LINK virtual COM port,
115200 8N1. The debugger connection drops while the MCU is in Stop (DBG_STOP not set); measure
the current on JP3 (IDD) if wanted.

## Expected result

```
PWR_StopWakeup: Stop 1, wake by RTC (5 s) or B1
entering Stop 1
wake-up 1 by RTC
entering Stop 1
wake-up 2 by B1
entering Stop 1
```

LED: on for 1 s after each wake-up, off in Stop.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `PWR_SetLowPowerMode`, `RTC_LSEStart`,
`RTC_LSEReady`, `RTC_ClockConfig`, `RTC_WriteProtectDisable`, `RTC_WakeupDisable`,
`RTC_WakeupConfig`, `RTC_WakeupClearFlag`, `RTC_WakeupEnable`, `RTC_WakeupFlag`,
`RTC_WriteProtectEnable`, `EXTI_SetGpioSource`, `EXTI_LineConfig`, `EXTI_ClearPending`,
`EXTI_GetPendingEdges`, `NVIC_ClearPending`, `NVIC_SetIrqPriority`, `NVIC_Enable`,
`USART_TxComplete`.
