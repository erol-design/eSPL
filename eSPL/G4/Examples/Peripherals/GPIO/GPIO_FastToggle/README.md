# GPIO_FastToggle

## Description

Toggles PA8 1000 times with the checked `GPIO_Write` and 1000 times with `GPIO_FastSet` /
`GPIO_FastReset` (`Inc/stm32g4_fast.h`, one store to BSRR / BRR), measures both bursts with the
DWT cycle counter (empty loop subtracted, interrupts masked) and prints cycles per high-low pair
and the resulting toggle frequency. First at 16 MHz (HSI16, 0 wait states), then every 2 s at
170 MHz (`Ex_SystemClock170MHz`, 4 wait states + ART). The fast path keeps its checks at compile
time (constant pin mask, SPL_DIAG with clang / AC6) and relies on the port being set up once with
`GPIO_Init` (caller duties Y1, Y2). Numbers depend on the check level and the compiler.

## Hardware

NUCLEO-G431RB, no wiring (scope on PA8 = Arduino D7, CN9 pin 8, UM2505 Table 15; optional).
HSE 24 MHz crystal (X3) for the 170 MHz part. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
GPIO_FastToggle: checked GPIO_Write vs GPIO_FastSet/Reset on PA8
check level 0
HCLK 16 MHz: loop only 4003 cycles / 1000, GPIO_Write 21 cycles per pair, GPIO_FastSet+Reset 4 cycles per pair (4000 kHz)
HCLK 170 MHz: loop only 4004 cycles / 1000, GPIO_Write 24 cycles per pair, GPIO_FastSet+Reset 4 cycles per pair (42500 kHz)
```

## Driver calls

`RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `GPIO_Write`, `GPIO_FastSet`,
`GPIO_FastReset`, plus the clock calls inside `Ex_SystemClock170MHz`. Direct (no driver API):
DWT cycle counter.
