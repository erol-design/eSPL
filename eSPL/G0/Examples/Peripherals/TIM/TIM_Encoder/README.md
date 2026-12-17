# TIM_Encoder

## Description

TIM3 in x4 encoder mode counts a quadrature signal on PA6 (A) and PA7 (B) in the range 0..399
(100-line encoder, 400 counts per turn). A self test drives A / B from PB4 / PB5 in software and
checks the count after 25 cycles forward (100), 10 cycles back (60) and one full turn forward
(60 again, the counter wraps at 400). Afterwards every change of the count is printed.

## Hardware

NUCLEO-G0B1RE. Self test (`EX_ENC_SIMULATE = 1`, default): wire PB4 (Arduino D5) to PA6 (D12)
and PB5 (D4) to PA7 (D11). Real encoder: build with `-DEX_ENC_SIMULATE=0`, connect A to PA6,
B to PA7, common to GND (internal pull-ups are on). Console: ST-LINK virtual COM port,
115200 8N1.

## Expected result

```
TIM_Encoder: TIM3 x4 encoder on PA6 (A) / PA7 (B), 400 counts per turn
25 cycles forward : count 100 (up)  OK
10 cycles backward: count 60 (down)  OK
one turn forward  : count 60 (up)  OK
```

LED: slow blink = self test OK, steady on = failed.

## Driver calls

`RCC_GpioClockEnable`, `RCC_EnablePeriphClock`, `GPIO_Init`, `GPIO_Write`, `TIM_BaseInit`,
`TIM_EncoderInit`, `TIM_GenerateUpdate`, `TIM_SetCounter`, `TIM_Enable`, `TIM_GetCounter`,
`TIM_GetDirection`.
