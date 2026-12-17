# RCC_Mco

## Description

The MCO output on PA8 shows seven clock sources in turn, 4 s each, with a divider that keeps the
pin at or below 24 MHz: SYSCLK / 4, HSI16 / 2, HSE / 4, PLLRCLK 80 MHz / 16, LSI, LSE, HSI48 / 2,
then MCO off for 4 s. Oscillators started only for the MCO (HSE, PLL, LSI, HSI48) are stopped
after the MCO has moved to the next source (RCC_StopOsc does not check MCO users). The LSE is
started once (backup-domain access) and left running.

## Hardware

NUCLEO-G431RB (HSE crystal X3 24 MHz, LSE crystal X2 32.768 kHz). Frequency counter or scope on
PA8 (Arduino D7, CN9 pin 8: check UM2505). Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
RCC_Mco: clock sources on PA8 (MCO), 4 s each
MCO = SYSCLK (HSI16) / 4  = 4 MHz
MCO = HSI16 / 2           = 8 MHz
MCO = HSE / 4             = 6 MHz
MCO = PLLRCLK 80 MHz / 16 = 5 MHz
MCO = LSI / 1             = ~32 kHz
MCO = LSE / 1             = 32768 Hz
MCO = HSI48 / 2           = 24 MHz
MCO off for 4 s
```

On PA8 the measured frequency follows each line; LD2 toggles at every step.

## Driver calls

`RCC_EnablePeriphClock`, `PWR_SetBackupAccess`, `RTC_LSEStart`, `RTC_LSEReady`,
`RCC_ConfigMco`, `RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `RCC_SetHseBypass`,
`RCC_StartOsc`, `RCC_GetOscReady`, `RCC_StopOsc`, `RCC_ConfigPll`, `RCC_EnablePll`,
`RCC_GetPllReady`, `RCC_DisablePll`.
