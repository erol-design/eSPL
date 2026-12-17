# VREFBUF_Reference

## Description

The voltage reference buffer and the VREF+ pin, checked with the ADC
(VREF+ = 3000 mV x VREFINT_CAL / VREFINT_DATA).

On the NUCLEO board (MB1367) VREF+ is always driven by the board: JP8 [1-2] (default) TL1431
3.25 V, JP8 [2-3] VDD. VREFBUF INTERNAL mode would fight that source, so the default build only
does what leaves the pin alone: VREFBUF stays EXTERNAL (reset mode), `VREFBUF_SetScale` is shown
with the buffer off together with the factory trim per scale, `VREFBUF_ReadyStatus` is shown to
return `SPL_ERR_STATE` in EXTERNAL mode, and the board VREF+ is measured once a second.

Build with `-DEX_VREFBUF_JP8_REMOVED=1` ONLY after removing JP8: the buffer then drives VREF+
with the 2.048 V and 2.5 V scales (5 s each, bounded ready poll, ADC disabled during the change
and recalibrated afterwards). Never run that build with JP8 fitted. On SKUs without VREFBUF
(G411xB) the program only prints that it needs another SKU.

## Hardware

NUCLEO-G431RB, no wiring (default build). For the internal-reference build: JP8 removed.
Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

Default build:

```
VREFBUF_Reference: VREFBUF and VREF+, checked with VREFINT
scale 2.048 V: factory trim 31 (buffer off)
scale 2.5 V  : factory trim 29 (buffer off)
scale 2.9 V  : factory trim 30 (buffer off)
VREFBUF_ReadyStatus: SPL_ERR_STATE (EXTERNAL mode, never ready), as expected
VREF+ is driven by the board (JP8): VREFBUF stays EXTERNAL.
Rebuild with -DEX_VREFBUF_JP8_REMOVED=1 only after removing JP8.
board VREF+    : VREF+ measured 3251 mV (expected about 3250 mV)
...
```

`-DEX_VREFBUF_JP8_REMOVED=1`, JP8 removed:

```
VREFBUF 2.048 V: VREF+ measured 2046 mV (expected about 2048 mV)
VREFBUF 2.5 V  : VREF+ measured 2498 mV (expected about 2500 mV)
```

## Driver calls

`RCC_EnablePeriphClock`, `VREFBUF_SetScale`, `VREFBUF_GetTrim`, `VREFBUF_ReadyStatus`,
`VREFBUF_SetMode` (internal-reference build only), `ADC_CommonClockConfig`,
`ADC_InternalChannelsConfig`, `ADC_PowerRegulator`, `ADC_RegularConfig`, `ADC_SetSamplingTime`,
`ADC_RegularSequenceConfig`, `ADC_StartCalibration`, `ADC_CalibrationDone`, `ADC_Enable`,
`ADC_Ready`, `ADC_Start`, `ADC_TryRead`, `ADC_StopRegular`, `ADC_RegularStopped`, `ADC_Disable`,
`ADC_Disabled`.
