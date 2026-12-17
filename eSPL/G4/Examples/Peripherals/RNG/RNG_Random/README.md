# RNG_Random

## Description

Reads 625 words (20 000 bits) from the true random number generator and runs two sanity checks:
the FIPS 140-2 monobit test (9726..10274 ones) and a continuous test (no two consecutive words
equal). They detect a stuck or broken source; they do not certify entropy. The RNG kernel clock
is CLK48 = HSI48 (48 MHz), SYSCLK stays HSI16; clock error detection is configured while
RNGEN = 0. The time from RNGEN = 1 to the first word and the average time per word are printed
(DWT cycle counter). A seed or clock error (`SPL_ERR_HW`) is printed with its SECS / SEIS /
CECS / CEIS bits and stops the program; it is never retried silently. A failed check prints FAIL
and stops in `Ex_Fatal`.

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

The words differ on every run; the times below are illustrative (not measured yet) and depend
on the silicon and the compiler.

```
RNG_Random: 20000 bits from the RNG
RNG kernel clock 48000000 Hz, HCLK 16000000 Hz
  0x6E05010D
  0x0AEF2C1C
  0x68C213CA
  0x2E50F25E
first word 1250 ns after RNGEN, then 1062 ns per word (incl. the checks)
ones 10017 of 20000 (9726..10274), repeated words 0  PASS
```

LED: slow blink after both checks passed.

## Driver calls

`RCC_StartOsc`, `RCC_GetOscReady`, `RCC_SetKernelClock`, `RCC_GetKernelClock`,
`RCC_EnablePeriphClock`, `RNG_Disable`, `RNG_ClockErrorDetectionConfig`, `RNG_Enable`,
`RNG_TryRead`, `RNG_GetErrors`.
