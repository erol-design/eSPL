# RTC_Alarm

## Description

Two RTC alarms with interrupt on the LSE calendar (set to 2026-01-01 12:00:00 at every start).
Alarm B masks every date / time field and compares the sub-second bits 7..0 with 127: a 1 Hz
tick in the middle of each second. Alarm A compares only the seconds; after each match the main
loop moves it 10 s ahead. Interrupt path: RTC -> EXTI line 17 (rising) -> RTC_Alarm_IRQn. The
main loop prints the time at every match and sleeps (WFI) in between.

## Hardware

NUCLEO-G431RB (LSE crystal X2 fitted), no wiring. Console: ST-LINK virtual COM port,
115200 8N1.

## Expected result

```
RTC_Alarm: alarm B every second (at .5 s), alarm A every 10 s
12:00:00  B
12:00:01  B
...
12:00:09  B
12:00:10  A, next at :20
12:00:10  B
12:00:11  B
```

Alarm A matches at the start of second :10, alarm B half a second later, so they are printed on
two lines.

LD2 toggles every second.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`,
`RTC_ClockConfig`, `RTC_WriteProtectDisable`, `RTC_EnterInit`, `RTC_InitReady`,
`RTC_SetPrescaler`, `RTC_SetHourFormat`, `RTC_SetTime`, `RTC_SetDate`, `RTC_ExitInit`,
`RTC_WriteProtectEnable`, `RTC_SyncReady`, `RTC_AlarmADisable`, `RTC_AlarmAClearFlag`,
`RTC_AlarmAConfig`, `RTC_AlarmAEnable`, `RTC_AlarmAFlag`, `RTC_AlarmBDisable`,
`RTC_AlarmBClearFlag`, `RTC_AlarmBConfig`, `RTC_AlarmSetSubsecond`, `RTC_AlarmBEnable`,
`RTC_AlarmBFlag`, `RTC_GetTimeDate`, `EXTI_ClearPending`, `EXTI_LineConfig`,
`NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`, `NVIC_Disable`.
