# CRS_Hsi48Trim

## Description

The clock recovery system measures HSI48 against the 32.768 kHz LSE (SYNC source LSE,
RELOAD 1463, FELIM 2 from `CRS_CalcReload` / `CRS_CalcErrorLimit`). First with the factory trim
(manual mode) the error at one SYNC event is printed, then automatic trimming runs until SYNCOK
and TRIM plus the remaining error are printed every second. With the LSE as SYNC the target is
1464 x 32768 Hz = 47.97 MHz (48 MHz is not a multiple of 32768 Hz); USB SOF gives exactly
48 MHz. Needs a SKU with CRS (G0B1 / G0C1), else it prints `CRS_Hsi48Trim: needs a SKU with CRS`.

## Hardware

NUCLEO-G0B1RE, LSE crystal X2 fitted (default), no wiring. Console: ST-LINK virtual COM port,
115200 8N1.

## Expected result

Values vary per chip and temperature:

```
CRS_Hsi48Trim: HSI48 trimmed against LSE
manual : TRIM 64, error 3 counts = 0.20 % (HSI48 slow)
auto   : SYNCOK after 1 ms
auto   : TRIM 66, error 0 counts = 0.00 % (HSI48 fast)
auto   : TRIM 66, error 1 counts = 0.06 % (HSI48 slow)
```

LED: toggles every second. A CRS error flag is printed and stops the example (`FATAL`).

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`, `RCC_StartOsc`,
`RCC_GetOscReady`, `CRS_Disable`, `CRS_CalcReload`, `CRS_CalcErrorLimit`, `CRS_Config`,
`CRS_ClearFlags`, `CRS_Enable`, `CRS_GetStatus`, `CRS_TrySyncOk`.
