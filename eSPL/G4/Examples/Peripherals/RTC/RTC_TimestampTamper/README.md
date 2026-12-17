# RTC_TimestampTamper

## Description

TAMP_IN2 on PA0 (level detection, active low, internal pull-up precharge, 4-sample filter at
128 Hz): pulling PA0 to GND erases the backup registers in hardware, and RTC_CR.TAMPTS latches
the calendar time of the event (sub-second resolution, printed in ms). After the wire is removed
the registers are written again. The RTC_TS / TAMP_IN1 pin PC13 is not used: it is the B1 button
and must stay static while the LSE runs (ES0431 2.2.8). Polled, no interrupts.

TAMPTS has no driver API; the example writes it directly in RTC_CR (documented in main.c).

## Hardware

NUCLEO-G431RB (LSE crystal X2 fitted). Tamper: connect PA0 (Arduino A0, CN8 pin 1: check UM2505) to GND for
about a second, then remove the wire. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
RTC_TimestampTamper: PA0 to GND = tamper (erase + timestamp)
backup registers written
backup: 0xA5A50000 0xA5A50001 0xA5A50002 0xA5A50003 ...
TAMPER on PA0
  timestamp 01-01 12:00:07.398
  backup: 0x00000000 0x00000000 0x00000000 0x00000000 ...
remove the wire from PA0
tamper released (6 further events while held)
backup registers written again
backup: 0xA5A50000 0xA5A50001 0xA5A50002 0xA5A50003 ...
```

LD2 toggles at every new tamper event.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`,
`RTC_ClockConfig`, `RTC_WriteProtectDisable`, `RTC_EnterInit`, `RTC_InitReady`,
`RTC_SetPrescaler`, `RTC_SetHourFormat`, `RTC_SetTime`, `RTC_SetDate`, `RTC_ExitInit`,
`RTC_TimestampConfig`, `RTC_WriteProtectEnable`, `RTC_TimestampGet`, `RTC_BackupWrite`,
`RTC_BackupRead`, `TAMP_InputConfig`, `TAMP_FilterConfig`, `TAMP_GetFlags`, `TAMP_ClearFlags`.
Direct register write (no API): `RTC->CR` TAMPTS.
