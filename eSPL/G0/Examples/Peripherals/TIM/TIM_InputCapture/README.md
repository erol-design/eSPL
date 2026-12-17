# TIM_InputCapture

## Description

TIM1 generates a 1 kHz PWM on PA8 whose duty cycle steps from 10 % to 90 %; TIM3 measures its
frequency and duty cycle with two capture channels (CH1 rising edge = period, CH2 falling edge =
high time) and the slave controller in reset mode. Each measurement is compared with the set
value (1 % tolerance).

## Hardware

NUCLEO-G0B1RE. Wire PA8 (Arduino D7) to PA6 (D12) and to PA7 (D11). Console: ST-LINK virtual
COM port, 115200 8N1.

## Expected result

```
TIM_InputCapture: TIM1 PWM on PA8 measured by TIM3 on PA6 / PA7
set 10.0 %  measured f = 1000 Hz, duty = 10.0 %  OK
set 20.0 %  measured f = 1000 Hz, duty = 20.0 %  OK
...
```

LED: blinking = all measurements OK, steady on = a measurement failed. A missing wire ends in
`FATAL status 7` (no capture within 10 ms).

## Driver calls

`RCC_GpioClockEnable`, `RCC_EnablePeriphClock`, `RCC_GetClocks`, `GPIO_Init`, `TIM_BaseInit`,
`TIM_OutputCompareInit`, `TIM_ChannelEnable`, `TIM_GenerateUpdate`, `TIM_MainOutputEnable`,
`TIM_Enable`, `TIM_InputCaptureInit`, `TIM_SlaveConfig`, `TIM_ClearFlags`, `TIM_GetCapture`,
`TIM_SetCompare`.
