# FMAC_IirFilter

## Description

A first-order IIR low-pass filter (direct form 1) in the filter math accelerator:
y[n] = 2^R (b0 x[n] + b1 x[n-1] + a1 y[n-1]) with b0 = b1 = 0.0625, a1 = 0.875 (pole 0.875,
DC gain 1, time constant 8 samples). The FMAC adds the feedback terms, so a1 is the negated
denominator coefficient of the usual H(z) notation. Input: 8 zeros, 56 samples of +0.75,
32 samples of -0.5.

- Run A (R = 0): X1 and Y are preloaded with one zero each (defined history: the first input
  gives the first output). The outputs are compared with a software model of the FMAC
  arithmetic, one step at a time with the previous FMAC output as feedback (no error build-up);
  PASS when every output is within 1 LSB (the bit-exact count is printed).
- Run B (R = 1, CLIPEN = 1): the gain 2 also multiplies the feedback, the loop gain becomes
  1.75 and the filter is unstable; with clipping the output saturates at 32767 and stays there.
  PASS when the last 16 outputs are 32767. FMAC_SR.SAT reports only a wrap of the 26-bit
  accumulator, not a clipped output, so it is expected to stay 0 (printed as information).
  Correct use of R: divide all coefficients by 2^R before loading.

Each run starts with `FMAC_Reset` and reloads buffers, coefficients and preloads. A failed check
prints FAIL and stops in `Ex_Fatal`.

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
FMAC_IirFilter: first-order IIR low-pass, then an unstable gain
run A (R = 0): n, x, FMAC y, model y
  7, 0, 0, 0
  15, 24576, 15527, 15527
  23, 24576, 21464, 21464
  31, 24576, 23504, 23504
  39, 24576, 24205, 24205
  47, 24576, 24447, 24447
  55, 24576, 24529, 24529
  63, 24576, 24557, 24557
  71, -16384, -1313, -1313
  79, -16384, -11208, -11208
  87, -16384, -14608, -14608
  95, -16384, -15775, -15775
run A: FMAC_SR 0x00000001, bit-exact 96 of 96, max difference 0 LSB (limit 1)  PASS
run B (R = 1, CLIPEN = 1): y[8..15] 3072 11520 26304 32767 32767 32767 32767 32767
run B: FMAC_SR 0x00000001 (SAT = accumulator wrap only), last 16 outputs clipped at 32767: yes  PASS
all PASS
```

The run B values before clipping assume the gain is applied to the q4.22 accumulator before the
truncation (not checked by the example). LED: slow blink after all checks passed.

## Driver calls

`RCC_EnablePeriphClock`, `FMAC_Reset`, `FMAC_GetState`, `FMAC_ConfigBuffers`,
`FMAC_ControlConfig`, `FMAC_LoadX2`, `FMAC_LoadX1`, `FMAC_LoadY`, `FMAC_FilterStart`,
`FMAC_TryWrite`, `FMAC_TryRead`, `FMAC_FilterStop`, `FMAC_GetFlags`.
