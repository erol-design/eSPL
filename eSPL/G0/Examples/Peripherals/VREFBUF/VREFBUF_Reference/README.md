# VREFBUF_Reference

## Description

Measures VREF+ with the ADC (VREFINT against VREF+, factory calibration VREFINT_CAL) and, in the
`EX_VREFPLUS_FREE=1` build, lets the internal buffer drive VREF+ with the 2.048 V scale
(datasheet VREFBUF_OUT typ 2.042 V) and the 2.5 V scale, five seconds each, recalibrating the
ADC after each reference change. Prints the VREFBUF factory trim and the ADC calibration
factor (0x00 / 0x7F flagged as the ES0548 2.6.6 case).

## Hardware

NUCLEO-G0B1RE, no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

**Caveat:** in INTERNAL mode VREFBUF drives the VREF+ pin. On NUCLEO-G0B1RE the MCU pin
PF4-VREF+ is wired to AVDD (3.3 V) on the board (UM2324: CN5 pin 8 "AVDD" = VREF+). Enabling the
buffer there would fight the supply, so the default build keeps VREFBUF in its reset mode
(EXTERNAL) and only measures VREF+ = VDDA. Build with `-DEX_VREFPLUS_FREE=1` only when VREF+ is
separated from VDDA (on NUCLEO-G0B1RE this needs a board modification) and decoupled to VSSA
(datasheet CL 0.5 .. 1.5 uF, e.g. 1 uF + 100 nF).

## Expected result

Default build:

```
VREFBUF_Reference: VREF+ from the internal buffer, checked with VREFINT
VREFBUF factory trim 31
ADC calibration factor 64
VREF+ is tied to VDDA on this board: VREFBUF stays off (EXTERNAL).
Rebuild with -DEX_VREFPLUS_FREE=1 on a board with a free VREF+ pin.
VREFBUF off  : VREF+ measured 3301 mV (expected 3300 mV)
```

`EX_VREFPLUS_FREE=1`: lines `2.048 V scale: VREF+ measured 2043 mV (expected 2042 mV)` and
`2.5 V scale  : VREF+ measured 2501 mV (expected 2500 mV)`, five each, alternating.

## Driver calls

`RCC_EnablePeriphClock`, `VREFBUF_GetTrim`, `VREFBUF_SetMode`, `VREFBUF_SetScale`,
`VREFBUF_ReadyStatus`, `ADC_CommonClockConfig`, `ADC_PowerRegulator`, `ADC_InternalChannelsConfig`,
`ADC_RegularSingleInit`, `ADC_ChannelConfigReady`, `ADC_StartCalibration`, `ADC_CalibrationDone`,
`ADC_GetCalibrationFactor`, `ADC_Enable`, `ADC_Ready`, `ADC_Start`, `ADC_TryRead`,
`ADC_StopRegular`, `ADC_RegularStopped`, `ADC_Disable`, `ADC_Disabled`.
