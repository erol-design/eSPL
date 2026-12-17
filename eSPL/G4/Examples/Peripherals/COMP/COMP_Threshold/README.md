# COMP_Threshold

## Description

COMP1 compares PA1 (non-inverting input) with a threshold from DAC3 channel 1 (internal DAC, no
pin; INMSEL 4), 20 mV hysteresis. The comparator output drives PA6 (AF8 = COMP1_OUT) in hardware
and raises EXTI line 21 on both edges; the COMP1_2_3 handler mirrors the level on LD2 and counts
edges, the main loop prints every change. B1 steps the threshold through 25 / 50 / 75 % of VREF+
with a plain `DAC_WriteData`, the comparator stays enabled.

## Hardware

NUCLEO-G431RB. Potentiometer or lab supply 0..3.3 V on PA1 (Arduino A1, check UM2505); optional scope or LED on
PA6 (Arduino D12, check UM2505). Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
COMP_Threshold: PA1 vs DAC3_CH1, output on PA6, EXTI 21
threshold: DAC3 code 2048 = 50 % of VREF+
start: PA1 below threshold
PA1 above threshold, edges 1
PA1 below threshold, edges 2
threshold: DAC3 code 3072 = 75 % of VREF+
```

## Driver calls

`RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `RCC_EnablePeriphClock`,
`DAC_SetHighFrequencyMode`, `DAC_ChannelConfig`, `DAC_Enable`, `DAC_Ready`, `DAC_WriteData`,
`COMP_Config`, `COMP_Enable`, `COMP_GetOutput`, `EXTI_LineConfig`, `EXTI_ClearPending`,
`EXTI_GetPending`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`.
