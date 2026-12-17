# IWDG_Window

## Description

Independent watchdog in window mode: 1001 ms timeout (reload 1000 + 1 count of 1 ms), window
500, so a refresh is accepted only 500..1001 ms after the previous one. The main loop refreshes
every 750 ms. While B1 is held the refresh comes 100 ms after the previous one, too early: the
IWDG resets the MCU at once. The reset cause is printed at every start.

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, 115200 8N1. The timing follows the
LSI (datasheet 29.5..34 kHz); 750 ms is inside the window for the whole range.

## Expected result

```
IWDG_Window: refresh every 750 ms; hold B1 to refresh too early
reset cause: PIN POWER
window open from 500 ms to 1001 ms after a refresh (nominal LSI)
refreshes: 4
refreshes: 8
B1: refresh after 100 ms (window still closed) -> reset

IWDG_Window: refresh every 750 ms; hold B1 to refresh too early
reset cause: IWDG (refresh outside the window, or timeout)
...
```

LED toggles at every refresh.

## Driver calls

`RCC_GetResetFlags`, `RCC_ClearResetFlags`, `IWDG_CalcTimeoutUs`, `IWDG_Start`,
`IWDG_SetPrescalerReload`, `IWDG_UpdateStatus`, `IWDG_SetWindow`, `IWDG_Refresh`.
