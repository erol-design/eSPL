# ADC_AnalogWatchdog

## Description

Analog watchdog 1 watches PA0 against the window 1.0 V .. 2.0 V (codes 1241..2482 at a nominal
3.3 V) on every conversion of a continuous ADC1 scan; the AWD filter sets the flag only after 4
consecutive out-of-window results. A one-word circular DMA keeps DR read (no overrun) and holds
the latest value. Every 20 ms the main loop reads and clears the AWD1 flag; LD2 is on while PA0
is outside the window and each state change is printed. The driver has no ADC interrupt API, so
the flag is polled.

## Hardware

NUCLEO-G431RB. Potentiometer (wiper on PA0 = Arduino A0, ends on 3V3 and GND) or a lab supply
0..3.3 V. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
ADC_AnalogWatchdog: PA0 window 1.0 V .. 2.0 V (AWD1, filter 4)
inside window:  PA0 1502 mV (raw 1864)
OUTSIDE window: PA0 2215 mV (raw 2749)
inside window:  PA0 1872 mV (raw 2324)
```

## Driver calls

`RCC_EnablePeriphClock`, `DMAMUX_SetRequest`, `DMA_Init`, `DMA_Enable`, `DMA_Flags`,
`RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `ADC_CommonClockConfig`,
`ADC_PowerRegulator`, `ADC_StartCalibration`, `ADC_CalibrationDone`, `ADC_RegularConfig`,
`ADC_SetSamplingTime`, `ADC_RegularSequenceConfig`, `ADC_EnableDma`, `ADC_Awd1Config`,
`ADC_Enable`, `ADC_Ready`, `ADC_ClearFlags`, `ADC_Start`, `ADC_GetFlags`.
