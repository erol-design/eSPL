# WWDG_EarlyWakeup

## Description

Window watchdog with the early wakeup interrupt: PCLK1 16 MHz, WDGTB 7 (32.8 ms per tick),
counter 0x7F (timeout 2.1 s), window 0x5F (refresh accepted only after about 1 s). The main
loop reads the counter and refreshes at 0x4F. Press B1 and the refreshes stop: at counter 0x40
the EWI handler prints a last message, about 33 ms later the WWDG resets the MCU. The reset
cause is printed at every start. EWIF is cleared after `WWDG_Enable` (G4 order, bench finding
T34), then the NVIC line is enabled.

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1. The WWDG keeps running
while a debugger halts the core.

## Expected result

```
WWDG_EarlyWakeup: refresh inside the window; press B1 to stop refreshing
reset cause: PIN
timeout 2097 ms, window opens after 1048 ms
refresh 1 at counter 0x0000004F
refresh 2 at counter 0x0000004F
B1: refresh stopped
EWI: counter at 0x40, reset in one tick (~33 ms)

WWDG_EarlyWakeup: refresh inside the window; press B1 to stop refreshing
reset cause: WWDG PIN
...
```

LD2 toggles at every refresh and stays on after B1. The PIN flag also appears after a watchdog
reset (the internal reset drives NRST).

## Driver calls

`RCC_GetResetFlags`, `RCC_ClearResetFlags`, `RCC_GetClocks`, `RCC_EnablePeriphClock`,
`WWDG_CalcTimeoutUs`, `WWDG_Config`, `NVIC_SetIrqPriority`, `WWDG_Enable`,
`WWDG_ClearEarlyWakeupFlag`, `NVIC_ClearPending`, `NVIC_Enable`, `WWDG_GetCounter`,
`WWDG_Refresh`.
