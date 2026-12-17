# EXTI_RisingFalling

## Description

The user button raises an EXTI interrupt on both edges. `EXTI_GetPendingEdges` tells the falling
edge (press) from the rising edge (release) without reading the pin; the handler time-stamps
them and the main loop prints the press duration. Edges within 20 ms of the previous accepted
edge are counted as contact bounce and ignored.

## Hardware

NUCLEO-G0B1RE, button B1 (PC13), no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
EXTI_RisingFalling: press and release B1, press duration in ms
pressed
released after 312 ms (presses 1, bounces ignored 0)
pressed
released after 1840 ms (presses 2, bounces ignored 2)
```

LED: on while the button is pressed.

## Driver calls

`EXTI_SetGpioSource`, `EXTI_ClearPending`, `EXTI_LineConfig`, `EXTI_GetPendingEdges`,
`NVIC_ClearPending`, `NVIC_SetIrqPriority`, `NVIC_Enable`.
