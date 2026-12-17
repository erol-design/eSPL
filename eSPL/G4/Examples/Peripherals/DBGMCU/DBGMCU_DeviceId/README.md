# DBGMCU_DeviceId

## Description

Identifies the chip and prepares it for debugging: DEV_ID / REV_ID with device line and
silicon revision letter (which errata apply), flash size and geometry, 96-bit unique ID
(`UID_BASE`, plain memory). Then the IWDG and TIM6 are frozen while the debugger halts the core;
a 1 s IWDG and a 1 kHz TIM6 counter run, and the TIM6 count is printed every second. Halting in
the debugger for more than 1 s does not reset the MCU, and TIM6 shows no jump. DBGMCU needs no
RCC clock on STM32G4; DBGMCU_CR survives a system reset (only power-on reset clears it).

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1. A debugger session
(ST-LINK) to try the freeze.

## Expected result

```
DBGMCU_DeviceId: identity and debug freeze
DEV_ID 0x00000468 (STM32G431/G441 (category 2)), REV_ID 0x00002001 (rev Z)
flash 128 KB, 1 bank(s), page 2048 B; UID 0x3530510B 0x48373231 0x003A0028
freeze in debug halt: IWDG 1, TIM6 1; DBGMCU_CR low-power debug 0x00000000
halt in the debugger > 1 s and resume: no IWDG reset
TIM6 count 1015, Ex_Millis 1040
TIM6 count 2025, Ex_Millis 2050
```

UID and REV_ID differ per chip. The counts are approximate: the loop runs in steps of
`Ex_DelayMs(100)` (101 ticks), so a line comes every 1010 ms and both numbers grow by about
1010 per line; TIM6 starts a few milliseconds before the first `last_print`, Ex_Millis counts
from the start-up (console output before the loop included).

## Driver calls

`DBGMCU_GetIdCode`, `DBGMCU_SetFreeze`, `DBGMCU_GetFreeze`, `DBGMCU_GetLowPowerDebug`,
`FLASH_GetGeometry`, `RCC_EnablePeriphClock`, `TIM_BaseInit`, `TIM_GenerateUpdate`, `TIM_Enable`,
`TIM_GetCounter`, `IWDG_Start`, `IWDG_SetPrescalerReload`, `IWDG_UpdateStatus`, `IWDG_Refresh`.
