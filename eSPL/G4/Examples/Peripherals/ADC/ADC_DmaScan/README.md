# ADC_DmaScan

## Description

ADC1 scans PA0, PA1, the temperature sensor (VTS, channel 16) and VREFINT (channel 18) in
continuous mode; DMA1 channel 1 stores the results in a circular buffer of 16 scans. Twice a
second the CPU averages the buffer and prints PA0 / PA1 in millivolts, the raw sensor value and
VREF+ (from VREFINT and its factory calibration). Shows two sampling times, circular ADC DMA with
the DMAMUX request (5 = ADC1), the separate DMA1 / DMAMUX1 clocks of the G4, calibration before
`ADC_EnableDma`, and an overrun check (OVRMOD = 0) that makes a lost sample visible. Prints
DEV_ID / REV_ID and warns on Rev Z (ES0431 2.5.8, scan DNL errata).

## Hardware

NUCLEO-G431RB. Voltages 0..VREF+ on PA0 (Arduino A0) and PA1 (Arduino A1, check UM2505); open inputs read
random values. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
ADC_DmaScan: PA0, PA1, VTS, VREFINT by circular DMA
DEV_ID 0x00000468, REV_ID 0x00002003
PA0 1651 mV, PA1 0 mV, VTS raw 925, VREF+ 3272 mV
...
```

REV_ID 0x2003 = Rev X (bench NUCLEO-G431RB); only on Rev Z (0x2001) the line ends with
"(Rev Z: ES0431 2.5.8 scan DNL errata applies)". One line every 500 ms; LD2 toggles with each line. A DMA overrun or bus error stops in `Ex_Fatal`.
VREF+ is about 3250 mV with JP8 [1-2] (TL1431) and VDD with JP8 [2-3].

## Driver calls

`DBGMCU_GetIdCode`, `RCC_GpioClockEnable`, `GPIO_StructInit`, `GPIO_Init`,
`RCC_EnablePeriphClock`, `DMAMUX_SetRequest`, `DMA_Init`, `DMA_Enable`, `DMA_Flags`,
`ADC_CommonClockConfig`, `ADC_PowerRegulator`, `ADC_StartCalibration`, `ADC_CalibrationDone`,
`ADC_InternalChannelsConfig`, `ADC_RegularConfig`, `ADC_SetSamplingTime`,
`ADC_RegularSequenceConfig`, `ADC_EnableDma`, `ADC_Enable`, `ADC_Ready`, `ADC_Start`,
`ADC_GetFlags`.
