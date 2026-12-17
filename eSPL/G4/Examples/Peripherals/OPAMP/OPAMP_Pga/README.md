# OPAMP_Pga

## Description

Internal chain DAC3_CH2 -> OPAMP3 (VP_SEL 3) -> internal output -> ADC2 channel 18, no wiring.
OPAMP3 is first offset-calibrated in normal mode (N pair then P pair, TRIMOFFSETx scanned
0..31 with a 3 ms wait per step, CALOUT read with the output on PB1); factory and user trims are
printed and a calibration without a CALOUT change is fatal. Then every 2 s the same DAC level
(code 200) is measured in follower mode and with PGA gain 2, 4, 8, 16, and the measured gain is
printed. OPAMP3 is used instead of OPAMP1 because OPAMP1 VOUT / VINM0 are the console pins
PA2 / PA3 on this board (calibration impossible, ES0431 2.7.1). On SKUs without OPAMP3 (G411xB)
the program only prints that it needs another SKU.

## Hardware

NUCLEO-G431RB, no wiring. Leave PB1 (morpho connector, check UM2505) and PB2 unconnected: PB1 carries the OPAMP3 output
during calibration. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
OPAMP_Pga: DAC3_CH2 -> OPAMP3 PGA -> ADC2_IN18 (internal)
OPAMP3 trim P factory 18 -> user 17, N factory 18 -> user 18
follower: 201 (DAC code 200)
PGA x2: 402, measured gain x1000 = 2000
PGA x4: 805, measured gain x1000 = 4004
PGA x8: 1609, measured gain x1000 = 8004
PGA x16: 3212, measured gain x1000 = 15980
```

The trims shown are those an internal hardware test found on the bench NUCLEO-G431RB (same scan); they differ
from chip to chip. The gain table repeats every 2 s; LD2 toggles.

## Driver calls

`RCC_EnablePeriphClock`, `RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`,
`DAC_SetHighFrequencyMode`, `DAC_ChannelConfig`, `DAC_Enable`, `DAC_Ready`, `DAC_WriteData`,
`OPAMP_Disable`, `OPAMP_Config`, `OPAMP_Enable`, `OPAMP_GetTrim`, `OPAMP_CalibrationEnter`,
`OPAMP_SetUserTrim`, `OPAMP_CalibrationOutput`, `OPAMP_CalibrationSelect`,
`OPAMP_CalibrationExit`, `ADC_CommonClockConfig`, `ADC_PowerRegulator`, `ADC_StartCalibration`,
`ADC_CalibrationDone`, `ADC_RegularConfig`, `ADC_OversamplingConfig`, `ADC_SetSamplingTime`,
`ADC_RegularSequenceConfig`, `ADC_Enable`, `ADC_Ready`, `ADC_Start`, `ADC_TryRead`.
