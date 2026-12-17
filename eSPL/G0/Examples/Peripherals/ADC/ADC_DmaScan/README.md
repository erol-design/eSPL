# ADC_DmaScan

## Description

The ADC scans PA0, PA1, the temperature sensor and VREFINT in continuous mode; DMA1 channel 1
stores the results in a circular buffer of 16 scans. Twice a second the CPU averages the buffer
and prints PA0 / PA1 in millivolts, the raw sensor value and VDDA (from VREFINT and its factory
calibration). Shows two sampling times (SMPSEL), circular ADC DMA and the DMAMUX request, and an
overrun check (OVRMOD = 0) that makes a lost sample visible.

## Hardware

NUCLEO-G0B1RE. Voltages 0..3.3 V on PA0 (Arduino A0) and PA1 (Arduino A1); open inputs read
random values. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
ADC_DmaScan: PA0, PA1, VSENSE, VREFINT by circular DMA
PA0 1650 mV, PA1 0 mV, VSENSE raw 940, VDDA 3301 mV
...
```

One line every 500 ms; LED toggles with each line. A DMA overrun or bus error stops in `Ex_Fatal`.

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`, `DMA_Init`, `DMAMUX_SetRequest`,
`DMA_Enable`, `DMA_Flags`, `ADC_CommonClockConfig`, `ADC_PowerRegulator`, `ADC_StartCalibration`,
`ADC_CalibrationDone`, `ADC_InternalChannelsConfig`, `ADC_RegularConfig`, `ADC_ChannelConfig`,
`ADC_ChannelConfigReady`, `ADC_SamplingConfig`, `ADC_EnableDma`, `ADC_Enable`, `ADC_Ready`,
`ADC_Start`, `ADC_GetFlags`.
