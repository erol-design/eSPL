# CORDIC_PhaseMagnitude

## Description

Cartesian to polar conversion with the CORDIC PHASE function: one calculation returns
atan2(y, x) / pi and sqrt(x^2 + y^2) (q1.31, PRECISION 6). Three parts:

1. 64 vectors of length 0.8 around the circle, compared with `atan2f` / `sqrtf`; limit 7168
   q1.31 LSB (RM0440 Table 118: 2^-19 + 2^-20 rounding, plus 2^-21 for the float reference).
2. The same sweep at length 0.01, printed as information: the precision drops in proportion to
   the magnitude below 0.5 (RM0440 Table 118 note 2), so small vectors are scaled up first.
3. int16 vectors (Pythagorean triples) placed in q1.31 by a shift of 16; the magnitude shifted
   back must equal the exact integer, the phase in millidegrees must match `atan2f` within
   2 mdeg, compared before rounding to whole mdeg (the smallest vector, modulus 0.153, is below
   0.5, where Table 118 note 2 lets the phase error grow to about 1.3 mdeg).

No sweep vector lies on the negative x axis, where atan2f returns +pi and the CORDIC may return
-pi (the same direction). A FAIL prints and stops in `Ex_Fatal`.

## Hardware

NUCLEO-G431RB, no wiring; the 24 MHz HSE crystal X3 is used for 170 MHz. Console: ST-LINK
virtual COM port, 115200 8N1.

## Expected result

```
CORDIC_PhaseMagnitude: atan2 and magnitude with the CORDIC
radius 0.8,  64 vectors: max error phase/pi 995, magnitude 1280 q1.31 LSB  PASS
radius 0.01, 64 vectors: max error phase/pi 60512, magnitude 1310 q1.31 LSB  (information: precision drops below modulus 0.5)
  (3000, 4000): magnitude 5000 (exact 5000), phase 53130 mdeg (atan2f 53130)
  (-5000, 12000): magnitude 13000 (exact 13000), phase 112620 mdeg (atan2f 112620)
  (7000, -24000): magnitude 25000 (exact 25000), phase -73740 mdeg (atan2f -73740)
  (-8000, -15000): magnitude 17000 (exact 17000), phase -118072 mdeg (atan2f -118072)
  (20000, 0): magnitude 20000 (exact 20000), phase 0 mdeg (atan2f 0)
integer vectors  PASS
all PASS
```

The error values above are illustrative (not measured yet) and depend on the silicon.
LED: slow blink after all checks passed.

## Driver calls

`RCC_EnablePeriphClock`, `CORDIC_ContextInit`, `CORDIC_Config`, `CORDIC_TryWrite`,
`CORDIC_TryRead` (plus the 170 MHz set-up in `Ex_SystemClock170MHz`).
