# FMAC_FirFilter

## Description

A 15-tap low-pass FIR filter (Hamming-windowed sinc, cutoff 0.1 fs, DC gain 1, q1.15) runs in
the filter math accelerator. The CPU feeds 128 input samples (0.4 sin at 0.02 fs plus 0.4 sin at
0.3 fs) with `FMAC_TryWrite` and reads the outputs with `FMAC_TryRead` in one polling loop. The
FMAC produces the first output when X1 holds 15 samples, so 128 inputs give 114 outputs. Every
output is compared with a bit-exact software model of the FMAC arithmetic (products truncated
to q4.22, sum truncated to q1.15; RM0440 18.3.7, checked on silicon by an internal hardware test). Also
printed: input and output peak (the 0.3 fs component is removed, -49 dB) and the cycles per
output for the FMAC (polled through the driver) and for the software model, at 170 MHz. A
mismatch or an OVFL / UNFL / SAT flag prints FAIL and stops in `Ex_Fatal`.

## Hardware

NUCLEO-G431RB, no wiring; the 24 MHz HSE crystal X3 is used for 170 MHz. Console: ST-LINK
virtual COM port, 115200 8N1.

## Expected result

```
FMAC_FirFilter: 15-tap low-pass FIR, FMAC vs software model
outputs 114, first: 9860 10807 11654 12203 12560 12833
input peak 25341, output peak 12834 (0.3 fs removed, 0.02 fs kept)
per output: FMAC 120 cycles (polled through the driver), software model 95 cycles
FMAC_SR 0x00000001, mismatches vs model 0  PASS
```

The cycle counts depend on the compiler. FMAC_SR 0x01 is YEMPTY (all outputs read).
LED: slow blink after the check passed.

## Driver calls

`RCC_EnablePeriphClock`, `FMAC_Reset`, `FMAC_GetState`, `FMAC_ConfigBuffers`,
`FMAC_ControlConfig`, `FMAC_LoadX2`, `FMAC_FilterStart`, `FMAC_TryWrite`, `FMAC_TryRead`,
`FMAC_FilterStop`, `FMAC_GetFlags` (plus the 170 MHz set-up in `Ex_SystemClock170MHz`).
