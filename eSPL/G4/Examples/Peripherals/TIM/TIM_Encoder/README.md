# TIM_Encoder

## Description

TIM3 counts a quadrature encoder in x4 mode on PA6 (A) and PA7 (B); ARR 399 gives the range of
a 100-line encoder (400 counts per turn, the counter wraps). With `EX_ENC_SIMULATE = 1`
(default) PA0 / PA1 generate the A / B signals in software and the example checks the counter
after 25 cycles forward (100), 10 cycles backward (60) and one full turn forward (60 again,
wrap). Afterwards every change of the count is printed. Build with `EX_ENC_SIMULATE=0` for a
real encoder on PA6 / PA7 (internal pull-ups on, input filter 8 samples).

## Hardware

NUCLEO-G431RB. Self test: wire PA0 to PA6 and PA1 to PA7 (connector labels A0 / D12 / A1 / D11:
check UM2505). Real
encoder: A to PA6, B to PA7, common to GND. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
TIM_Encoder: TIM3 x4 encoder on PA6 (A) / PA7 (B), 400 counts per turn
25 cycles forward : count 100 (up)  OK
10 cycles backward: count 60 (down)  OK
one turn forward  : count 60 (up)  OK
```

LD2: slow blink = self test OK, steady on = a check failed.

## Driver calls

`RCC_GpioClockEnable`, `RCC_EnablePeriphClock`, `GPIO_StructInit`, `GPIO_Init`, `GPIO_Write`,
`TIM_BaseInit`, `TIM_EncoderInit`, `TIM_GenerateUpdate`, `TIM_SetCounter`, `TIM_Enable`,
`TIM_GetCounter`, `TIM_GetDirection`.
