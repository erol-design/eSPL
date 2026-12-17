# ADC_Temperature

## Description

Die temperature from the internal sensor (ADC1 channel 16) once a second, computed with the
factory values TS_CAL1 (30 C), TS_CAL2 (130 C) and VREFINT_CAL and compensated for the actual
VREF+ measured on VREFINT (channel 18). Hardware oversampling 16x with a 4-bit shift gives a quiet
12-bit result. Shows the internal-channel enables and their start-up wait, the oversampling
configuration (the driver refuses settings wider than 16 bits) and the ES0431 2.5.9 workaround:
each measurement runs the sequence twice and keeps the second result.

## Hardware

NUCLEO-G431RB, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
ADC_Temperature: internal sensor, factory calibration, 16x oversampling
TS_CAL1 1037, TS_CAL2 1373, VREFINT_CAL 1657
T = 21.7 C (VTS raw 925, VREFINT raw 1519, VREF+ 3272 mV)
T = 22.0 C (VTS raw 926, VREFINT raw 1519, VREF+ 3272 mV)
...
```

Calibration words and raw values are those of the bench NUCLEO-G431RB (internal hardware test); they
differ from chip to chip, T follows the formula in main.c (integer truncation).
One line per second, LD2 toggles. Touching the MCU raises the value within seconds.
Implausible calibration words stop in `Ex_Fatal`.

## Driver calls

`RCC_EnablePeriphClock`, `ADC_CommonClockConfig`, `ADC_PowerRegulator`, `ADC_StartCalibration`,
`ADC_CalibrationDone`, `ADC_InternalChannelsConfig`, `ADC_RegularConfig`,
`ADC_OversamplingConfig`, `ADC_SetSamplingTime`, `ADC_RegularSequenceConfig`, `ADC_Enable`,
`ADC_Ready`, `ADC_Start`, `ADC_TryRead`.
