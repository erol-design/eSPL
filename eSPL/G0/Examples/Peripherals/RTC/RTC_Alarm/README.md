# RTC_Alarm

## Description

Two RTC alarms with interrupt on the LSE calendar: alarm B has every field masked and fires each
second; alarm A compares only the seconds and is moved 10 s ahead by the main loop after each
match, so it fires every 10 s. The calendar is set to 12:00:00 at every start; alarms left
enabled by an earlier run are disabled first.

## Hardware

NUCLEO-G0B1RE (LSE crystal X2 fitted), no wiring. Console: ST-LINK virtual COM port,
115200 8N1.

## Expected result

```
RTC_Alarm: alarm B every second, alarm A every 10 s
12:00:01  B
...
12:00:10  B  A, next at :20
12:00:11  B
...
```

LED toggles with alarm B (every second). A missing LSE crystal ends in `FATAL status 7`.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`,
`RTC_ClockConfig`, `RTC_WriteProtectDisable`, `RTC_EnterInit`, `RTC_InitReady`,
`RTC_SetPrescaler`, `RTC_SetHourFormat`, `RTC_SetTime`, `RTC_SetDate`, `RTC_ExitInit`,
`RTC_WriteProtectEnable`, `RTC_AlarmADisable`, `RTC_AlarmAConfig`, `RTC_AlarmAEnable`,
`RTC_AlarmAFlag`, `RTC_AlarmAClearFlag`, `RTC_AlarmBDisable`, `RTC_AlarmBConfig`,
`RTC_AlarmBEnable`, `RTC_AlarmBFlag`, `RTC_AlarmBClearFlag`, `RTC_GetTimeDate`,
`EXTI_LineConfig`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`, `NVIC_Disable`.
