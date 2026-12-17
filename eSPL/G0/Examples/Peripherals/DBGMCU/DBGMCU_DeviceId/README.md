# DBGMCU_DeviceId

## Description

Prints DEV_ID / REV_ID with the device line and silicon revision (ES0548 letters for DEV_ID
0x467), the flash size and the 96-bit unique ID. Then freezes the IWDG and TIM14 in debug halt,
starts a 1 s IWDG and a 1 kHz TIM14 counter and prints the counter every second. Halt the program
in the debugger for more than 1 s and resume: no watchdog reset, and the TIM14 count has no jump.
On G050/G051/G061 (DBG_APB_FZ1 read-back erratum) the IWDG freeze is written with
`DBGMCU_WriteFreeze1`.

## Hardware

NUCLEO-G0B1RE, no wiring; a debugger session (ST-LINK) to try the freeze. Console: ST-LINK
virtual COM port, 115200 8N1.

## Expected result

```
DBGMCU_DeviceId: identity and debug freeze
DEV_ID 0x00000467 (STM32G0B0/G0B1/G0C1), REV_ID 0x00001001 (rev Z)
flash 512 KB, UID 0x........ 0x........ 0x........
freeze in debug halt: IWDG 1, TIM14 1; DBG_CR low-power debug 0x00000000
halt in the debugger > 1 s and resume: no IWDG reset
TIM14 count 1000, Ex_Millis 1012
TIM14 count 2000, Ex_Millis 2012
```

The TIM14 count wraps at 65535. LED: toggles every second.

## Driver calls

`RCC_EnablePeriphClock`, `DBGMCU_GetIdCode`, `DBGMCU_SetFreeze`, `DBGMCU_WriteFreeze1`,
`DBGMCU_GetFreeze`, `DBGMCU_GetLowPowerDebug`, `FLASH_GetGeometry`, `TIM_BaseInit`,
`TIM_GenerateUpdate`, `TIM_Enable`, `TIM_GetCounter`, `IWDG_Start`, `IWDG_SetPrescalerReload`,
`IWDG_UpdateStatus`, `IWDG_Refresh`.
