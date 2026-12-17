# IWDG_Window

## Description

Independent watchdog in window mode: LSI / 32, reload 1000 (timeout 1001 ms), window 500
(refresh accepted only 500..1001 ms after the previous one, nominal LSI). The main loop
refreshes every 750 ms, inside the window for the whole datasheet LSI range (29.5..34 kHz).
Hold B1: the next refresh comes 100 ms after the previous one, the window is still closed, and
the IWDG resets the MCU at once. The reset cause is printed (and then cleared) at every start.

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1. The IWDG keeps
running while a debugger halts the core.

## Expected result

```
IWDG_Window: refresh every 750 ms; hold B1 to refresh too early
reset cause: PIN
window open from 500 ms to 1001 ms after a refresh (nominal LSI)
refreshes: 4
refreshes: 8
B1: refresh after 100 ms (window still closed) -> reset

IWDG_Window: refresh every 750 ms; hold B1 to refresh too early
reset cause: IWDG (refresh outside the window, or timeout) PIN
...
```

The PIN flag also appears after an IWDG reset (the internal reset drives NRST). LD2 toggles at
every refresh.

## Driver calls

`RCC_GetResetFlags`, `RCC_ClearResetFlags`, `IWDG_CalcTimeoutUs`, `IWDG_Start`,
`IWDG_SetPrescalerReload`, `IWDG_UpdateStatus`, `IWDG_SetWindow`, `IWDG_Refresh`.
