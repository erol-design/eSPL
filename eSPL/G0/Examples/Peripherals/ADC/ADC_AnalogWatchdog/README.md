# ADC_AnalogWatchdog

## Description

Analog watchdog 1 checks every conversion of PA0 against the window 1241..2482 (about
1.0 V .. 2.0 V at VDDA = 3.3 V) in hardware. The LED is on while PA0 is outside the window; each
change of state is printed. Continuous conversion with WAIT = 1 means no conversion is lost and
no overrun occurs. The AWD1 flag is polled: the driver has no ADC interrupt-enable API.

## Hardware

NUCLEO-G0B1RE. Potentiometer (or adjustable voltage 0..3.3 V) on PA0 (Arduino A0). Console:
ST-LINK virtual COM port, 115200 8N1. The watchdog has no hysteresis: a noisy voltage right at a
threshold prints several lines.

## Expected result

```
ADC_AnalogWatchdog: PA0 window 1.0 V .. 2.0 V (AWD1)
inside window:  PA0 1502 mV (raw 1864)
OUTSIDE window: PA0 2015 mV (raw 2501)
inside window:  PA0 1988 mV (raw 2467)
```

## Driver calls

`RCC_GpioClockEnable`, `GPIO_Init`, `RCC_EnablePeriphClock`, `ADC_CommonClockConfig`,
`ADC_PowerRegulator`, `ADC_StartCalibration`, `ADC_CalibrationDone`, `ADC_RegularConfig`,
`ADC_LowPowerConfig`, `ADC_ChannelConfig`, `ADC_ChannelConfigReady`, `ADC_SamplingConfig`,
`ADC_Awd1Config`, `ADC_Enable`, `ADC_Ready`, `ADC_Start`, `ADC_GetFlags`, `ADC_ClearFlags`,
`ADC_TryRead`.
