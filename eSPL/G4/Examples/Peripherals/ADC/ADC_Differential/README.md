# ADC_Differential

## Description

ADC1 channel 1 in differential mode measures PA0 (VINP1) minus PA1 (VINN1) twice a second; a
single-ended VREFINT rank gives VREF+. The offset-binary result (2048 = 0 V) is converted to a
signed millivolt value: Vdiff = (DATA - 2048) x VREF+ / 2048. Shows `ADC_SetDifferentialChannels`
with the ADC disabled and the two calibrations (single-ended and differential factors, both
printed), the caller duty of keeping channel 2 (the negative input) out of the sequence, and the
ES0431 2.5.9 double conversion.

## Hardware

NUCLEO-G431RB. Two voltages 0..VREF+ on PA0 (Arduino A0, +) and PA1 (Arduino A1, check UM2505; -), e.g. two
potentiometers or a divider; best accuracy with the common mode near VREF+ / 2. Open inputs read
random values. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
ADC_Differential: PA0 - PA1 on ADC1 channel 1 (differential)
calibration factors: single 63, differential 61
PA0 - PA1 = 501 mV (raw 2364, VREF+ 3251 mV)
PA0 - PA1 = -1209 mV (raw 1286, VREF+ 3250 mV)
```

## Driver calls

`RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`, `RCC_EnablePeriphClock`,
`ADC_CommonClockConfig`, `ADC_PowerRegulator`, `ADC_SetDifferentialChannels`,
`ADC_StartCalibrationMode`, `ADC_CalibrationDone`, `ADC_GetCalibrationFactors`,
`ADC_InternalChannelsConfig`, `ADC_RegularConfig`, `ADC_SetSamplingTime`,
`ADC_RegularSequenceConfig`, `ADC_Enable`, `ADC_Ready`, `ADC_Start`, `ADC_TryRead`.
