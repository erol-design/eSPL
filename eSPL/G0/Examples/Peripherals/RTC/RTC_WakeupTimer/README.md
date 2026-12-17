# RTC_WakeupTimer

## Description

The MCU waits in Stop 1 mode; the RTC wake-up timer (RTCCLK / 16, reload 2047 = 1 s) wakes it
through EXTI line 19 once per second. After each wake-up the calendar shadow registers are
resynchronized (`RTC_ClearSync`, then `RTC_SyncReady`), the time is printed, and the MCU stops
again. The calendar is set to 12:00:00 at every start.

## Hardware

NUCLEO-G0B1RE (LSE crystal X2 fitted), no wiring. Console: ST-LINK virtual COM port,
115200 8N1. Run without a debug session (the debug connection drops in Stop).

## Expected result

```
RTC_WakeupTimer: Stop 1, RTC wake-up timer every second
12:00:01  wake-up 1
12:00:02  wake-up 2
12:00:03  wake-up 3
```

LED toggles at every wake-up. A missing LSE crystal ends in `FATAL status 7`.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`,
`RTC_ClockConfig`, `RTC_WriteProtectDisable`, `RTC_EnterInit`, `RTC_InitReady`,
`RTC_SetPrescaler`, `RTC_SetHourFormat`, `RTC_SetTime`, `RTC_SetDate`, `RTC_ExitInit`,
`RTC_WriteProtectEnable`, `RTC_WakeupDisable`, `RTC_WakeupConfig`, `RTC_WakeupClearFlag`,
`RTC_WakeupEnable`, `RTC_WakeupFlag`, `RTC_ClearSync`, `RTC_SyncReady`, `RTC_GetTimeDate`,
`EXTI_LineConfig`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`, `NVIC_Disable`,
`PWR_SetLowPowerMode`, `USART_Disable`.
