# RNG_Random

## Description

Reads 625 words (20 000 bits) from the true random number generator at its validated 48 MHz
clock (PLLQ from HSI16, SYSCLK unchanged), prints the first four, and runs two sanity checks: the
FIPS 140-2 monobit test (9726..10274 ones) and "no two consecutive words equal". A seed or clock
error is printed (SEIS / SECS / CEIS / CECS) and stops the example; it is never hidden.

## Hardware

Needs a device with RNG: STM32G041 / G061 / G081 / G0C1. **NUCLEO-G0B1RE has no RNG** (the
example builds there and prints that it needs another SKU); build-verified for STM32G0C1. Run it on
such a board (for example STM32G081B-EVAL) with the device / linker script options and the
`Examples/Basic/ex_board.h` pin macros adapted. No wiring. Console 115200 8N1.

## Expected result

```
RNG_Random: 20000 bits from the RNG
RNG clock 48000000 Hz
  0x........
  0x........
  0x........
  0x........
ones 10012 of 20000 (9726..10274), repeated words 0  OK
```

The words and the number of ones change on every run. LED: slow blink = all OK, fast blink = a
check failed.

## Driver calls

`RCC_EnablePeriphClock`, `RCC_ConfigPll`, `RCC_EnablePll`, `RCC_GetPllReady`,
`RCC_SetKernelClock`, `RCC_SetRngDivider`, `RCC_GetKernelClock`, `RNG_ClockErrorDetectionConfig`,
`RNG_Enable`, `RNG_TryRead`, `RNG_GetErrors`, `RNG_Disable`.
