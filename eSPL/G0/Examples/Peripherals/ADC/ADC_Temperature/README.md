# ADC_Temperature

## Description

Reads the internal temperature sensor once a second with 16x hardware oversampling and converts
it to degrees Celsius with the factory calibration values TS_CAL1 (30 C) and TS_CAL2 (130 C),
compensated for the real VDDA (measured with VREFINT). If the TS_CAL2 word is erased or not
above TS_CAL1 the example prints that and uses TS_CAL1 with the datasheet typical slope
2.5 mV/C instead; every line names the method used.

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
ADC_Temperature: internal sensor, factory calibration
TS_CAL1 1034, TS_CAL2 1372, VREFINT_CAL 1655
T = 27.6 C (TS raw 932, VDDA 3302 mV, two-point)
...
```

(Numbers differ per chip.) The die is a few degrees warmer than the room. LED toggles every
second.

## Driver calls

`RCC_EnablePeriphClock`, `ADC_CommonClockConfig`, `ADC_PowerRegulator`, `ADC_StartCalibration`,
`ADC_CalibrationDone`, `ADC_InternalChannelsConfig`, `ADC_RegularConfig`,
`ADC_OversamplingConfig`, `ADC_ChannelConfig`, `ADC_ChannelConfigReady`, `ADC_SamplingConfig`,
`ADC_Enable`, `ADC_Ready`, `ADC_Start`, `ADC_TryRead`.
