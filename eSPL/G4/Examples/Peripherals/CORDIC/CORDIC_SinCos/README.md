# CORDIC_SinCos

## Description

Cosine and sine of 256 angles over the full circle (step 1.41 deg) with the CORDIC coprocessor,
compared with `cosf` / `sinf`:

- q1.31 run: angle / pi as ARG1, modulus 0x7FFFFFFF as ARG2 (two writes), cosine and sine
  read back (two reads), PRECISION 6 (24 iterations). Limit 7168 q1.31 LSB = RM0440 Table 118
  residual error 2^-19 + rounding 2^-20 + 2^-21 for the float reference.
- q1.15 run: the same sweep packed in one write / one read (`CORDIC_PackQ15`,
  `CORDIC_UnpackQ15`). Limit 2^-15 + 2^-21 (66560 q1.31 LSB).
- Timing: cycles per cosine + sine pair, CORDIC through the driver against `cosf` + `sinf`, at
  170 MHz (DWT cycle counter).

Shows the caller duties of the driver: AHB clock first, one caller-owned context, configuration
only with an empty result path, both 32-bit arguments written after a function change, the
caller's scaling (angle / pi), and a bounded result poll. A FAIL prints and stops in `Ex_Fatal`.

## Hardware

NUCLEO-G431RB, no wiring; the 24 MHz HSE crystal X3 is used for 170 MHz. Console: ST-LINK
virtual COM port, 115200 8N1.

## Expected result

```
CORDIC_SinCos: CORDIC cos/sin vs cosf/sinf
  angle -180 deg: cos -2147483647, sin 0 (q1.31)
  angle -90 deg: cos 0, sin -2147483647 (q1.31)
  angle 0 deg: cos 2147483646, sin 0 (q1.31)
  angle 90 deg: cos 0, sin 2147483646 (q1.31)
q1.31 cos/sin, 256 angles, max error 2671 q1.31 LSB (limit 7168)  PASS
q1.15 cos/sin, 256 angles, max error 41280 q1.31 LSB (limit 66560)  PASS
per cos+sin pair: CORDIC via driver 210 cycles, cosf+sinf 690 cycles (HCLK 170 MHz)
all PASS
```

The last digits of the results and the cycle counts depend on the silicon and the compiler.
LED: slow blink after all checks passed.

## Driver calls

`RCC_EnablePeriphClock`, `CORDIC_ContextInit`, `CORDIC_Config`, `CORDIC_TryWrite`,
`CORDIC_TryRead`, `CORDIC_PackQ15`, `CORDIC_UnpackQ15` (plus the 170 MHz set-up in
`Ex_SystemClock170MHz`: PWR, FLASH, RCC).
