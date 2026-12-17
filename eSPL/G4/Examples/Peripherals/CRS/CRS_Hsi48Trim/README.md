# CRS_Hsi48Trim

## Description

The clock recovery system measures HSI48 against the 32.768 kHz LSE crystal (SYNCSRC = LSE,
RELOAD 1463, FELIM 2). First with manual trim (TRIM 64): the frequency error of one SYNC period
is printed. Then with automatic trim: after SYNCOK, TRIM and the remaining error are printed once
per second. CRS error flags (SYNCERR, SYNCMISS, TRIMOVF) are printed and stop the example.

## Hardware

NUCLEO-G431RB (LSE crystal X2 fitted), no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
CRS_Hsi48Trim: HSI48 trimmed against LSE
manual : TRIM 64, error 3 counts = 0.20 % (HSI48 fast)
auto   : SYNCOK after 0 ms
auto   : TRIM 62, error 1 counts = 0.06 % (HSI48 slow)
auto   : TRIM 62, error 0 counts = 0.00 % (HSI48 fast)
```

The manual error depends on the part and the temperature. With automatic trim SYNCOK means an
error below 3 x FELIM (6 counts); once trimmed it is typically 0..2 counts. FELIM 2 comes from the
maximum HSI48 trim step 0.18 % (DS12288 Table 44: 0.11 % typ / 0.18 % max). LD2 toggles every
second.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`,
`RCC_StartOsc`, `RCC_GetOscReady`, `CRS_Disable`, `CRS_CalcReload`, `CRS_CalcErrorLimit`,
`CRS_Config`, `CRS_ClearFlags`, `CRS_Enable`, `CRS_GetStatus`, `CRS_TrySyncOk`.
