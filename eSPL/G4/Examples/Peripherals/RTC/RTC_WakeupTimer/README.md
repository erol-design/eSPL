# RTC_WakeupTimer

## Description

The RTC wake-up timer (RTCCLK / 16 = 2048 Hz, reload 2047, period 1 s) brings the MCU out of
Stop 1 once per second through EXTI line 20 and RTC_WKUP_IRQn. After each wake-up the calendar
shadow registers are resynchronised (RTC_ClearSync, RSF), the time is printed and LD2 toggles;
then the console is drained and the MCU stops again.

## Hardware

NUCLEO-G431RB (LSE crystal X2 fitted), no wiring. Console: ST-LINK virtual COM port,
115200 8N1. Run without a debug session (the connection drops in Stop).

## Expected result

```
RTC_WakeupTimer: Stop 1, RTC wake-up timer every second
12:00:01  wake-up 1
12:00:02  wake-up 2
12:00:03  wake-up 3
```

The wake-up timer and the calendar both run from the LSE, but they start a few RTCCLK cycles
apart (the calendar restarts 4 RTCCLK cycles after the init mode is left, the wake-up timer when
WUTE is set). If the timer edge comes just before the calendar second ticks, every line shows the
second one lower (`12:00:00  wake-up 1`, ...); the phase stays the same for the whole run.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`,
`RTC_ClockConfig`, `RTC_WriteProtectDisable`, `RTC_EnterInit`, `RTC_InitReady`,
`RTC_SetPrescaler`, `RTC_SetHourFormat`, `RTC_SetTime`, `RTC_SetDate`, `RTC_ExitInit`,
`RTC_WriteProtectEnable`, `RTC_WakeupDisable`, `RTC_WakeupConfig`, `RTC_WakeupClearFlag`,
`RTC_WakeupEnable`, `RTC_WakeupFlag`, `RTC_ClearSync`, `RTC_SyncReady`, `RTC_GetTimeDate`,
`EXTI_ClearPending`, `EXTI_LineConfig`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`,
`NVIC_Enable`, `NVIC_Disable`, `PWR_SetLowPowerMode`, `USART_TxComplete` (in
`Ex_ConsoleIdle`).
