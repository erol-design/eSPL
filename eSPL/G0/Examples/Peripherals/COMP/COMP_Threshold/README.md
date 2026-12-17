# COMP_Threshold

## Description

COMP1 compares PA1 with 1/2 VREFINT (about 0.61 V) with medium hysteresis. The output drives PA6
directly (alternate function COMP1_OUT, no CPU in the path) and raises EXTI line 17 on both
edges; the interrupt copies the level to the LED and counts the edges, the main loop prints each
change.

## Hardware

NUCLEO-G0B1RE. Potentiometer (0..3.3 V) on PA1 (Arduino A1); optional scope or LED on PA6
(Arduino D12). Needs a SKU with COMP (others print `COMP_Threshold: needs a SKU with COMP`).
Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
COMP_Threshold: PA1 vs 1/2 VREFINT, output on PA6, EXTI 17
start: PA1 below threshold
PA1 above threshold, rising edges 1, falling edges 0
PA1 below threshold, rising edges 1, falling edges 1
```

LED and PA6 high while PA1 is above about 0.61 V.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`, `COMP_Config`, `COMP_Enable`,
`COMP_GetOutput`, `EXTI_ClearPending`, `EXTI_LineConfig`, `EXTI_GetPendingEdges`,
`NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`.
