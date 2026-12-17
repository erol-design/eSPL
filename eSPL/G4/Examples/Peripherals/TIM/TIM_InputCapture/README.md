# TIM_InputCapture

## Description

TIM1 generates a 1 kHz PWM on PA8 whose duty steps from 10 % to 90 % every second; TIM3 measures
it with two capture channels: CH1 (PA6) captures the rising edges, CH2 (PA7) the falling edges.
TIM3 runs free at 16 MHz (62.5 ns resolution); the period is the difference of two rising-edge
captures, the high time the difference falling - rising, both modulo 65536 (one counter wrap
between two captures is harmless). Each measurement is checked against the set value (1 %
frequency, 1 % absolute duty).

The G4 TIM driver has no slave-mode API (reset on TI1), and a capture channel always uses its
own pin, so the signal goes to two pins.

## Hardware

NUCLEO-G431RB. Wire PA8 to PA6 and to PA7 (connector labels D7 / D12 / D11: check UM2505).
Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
TIM_InputCapture: TIM1 PWM on PA8 measured by TIM3 on PA6 / PA7
set 10.0 %  period 16000 counts, f = 1000 Hz, duty = 10.0 %  OK
set 20.0 %  period 16000 counts, f = 1000 Hz, duty = 20.0 %  OK
set 30.0 %  period 16000 counts, f = 1000 Hz, duty = 30.0 %  OK
```

Without the wires the capture times out: `FATAL status ... at line ...` (SPL_ERR_TIMEOUT).
LD2: blinking = every measurement OK, steady on = a measurement failed.

## Driver calls

`RCC_GpioClockEnable`, `RCC_EnablePeriphClock`, `RCC_GetClocks`, `GPIO_StructInit`, `GPIO_Init`,
`TIM_BaseInit`, `TIM_OutputCompareInit`, `TIM_GenerateUpdate`, `TIM_ChannelEnable`,
`TIM_BreakDeadTimeInit`, `TIM_MainOutputEnable`, `TIM_Enable`, `TIM_InputCaptureInit`, `TIM_ClearFlags`,
`TIM_GetCapture`, `TIM_SetCompare`.
