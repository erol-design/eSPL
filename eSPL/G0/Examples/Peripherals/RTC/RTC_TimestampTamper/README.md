# RTC_TimestampTamper

## Description

Timestamp: the user button B1 sits on PC13 = RTC_TS; each press latches the calendar time with a
1/256 s sub-second resolution, printed in milliseconds. Tamper: TAMP_IN2 on PA0 (level detection,
active low, internal pull-up, 4-sample filter at 128 Hz); pulling PA0 to GND erases the five
backup registers in hardware. After the wire is removed the registers are written again. Both
functions are polled.

## Hardware

NUCLEO-G0B1RE (LSE crystal X2 fitted). Tamper: connect PA0 (Arduino A0) to GND briefly.
Console: ST-LINK virtual COM port, 115200 8N1. ES0548 2.2.6: pressing B1 (PC13) can disturb the
LSE crystal slightly.

## Expected result

```
RTC_TimestampTamper: B1 = timestamp, PA0 to GND = tamper
backup registers written
backup: 0xA5A50000 0xA5A50001 0xA5A50002 0xA5A50003 0xA5A50004
timestamp 12:00:04.523
TAMPER on PA0: backup: 0x00000000 0x00000000 0x00000000 0x00000000 0x00000000
remove the wire from PA0
tamper released, backup registers written again
backup: 0xA5A50000 0xA5A50001 0xA5A50002 0xA5A50003 0xA5A50004
```

LED toggles at every timestamp.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`,
`RTC_ClockConfig`, `RTC_WriteProtectDisable`, `RTC_EnterInit`, `RTC_InitReady`,
`RTC_SetPrescaler`, `RTC_SetHourFormat`, `RTC_SetTime`, `RTC_SetDate`, `RTC_ExitInit`,
`RTC_TimestampConfig`, `RTC_WriteProtectEnable`, `RTC_TimestampGet`, `RTC_BackupWrite`,
`RTC_BackupRead`, `TAMP_FilterConfig`, `TAMP_InputConfig`, `TAMP_GetFlags`, `TAMP_ClearFlags`.
