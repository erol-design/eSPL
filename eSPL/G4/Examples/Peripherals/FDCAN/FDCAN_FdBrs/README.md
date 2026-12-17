# FDCAN_FdBrs

## Description

CAN FD with bit rate switch in FDCAN1 internal loop-back: nominal 500 kbit/s, data 2 Mbit/s,
kernel clock HSE 24 MHz, transceiver delay compensation on (TDCO = data sample point, 9 mtq).
Sends FD frames of 12, 32, 64 bytes with BRS, 64 bytes without BRS, a 20-byte FD frame with a
29-bit ID and a classic frame, and compares ID, IDE, FDF, BRS, length, raw DLC and data. Also
shows that `FDCAN_LengthToDlc` refuses a length the FD format cannot carry (33) and how
`FDCAN_DlcToLength` maps DLC 15 in classic and FD format.

## Hardware

NUCLEO-G431RB (HSE crystal X3 24 MHz), no wiring. Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
FDCAN_FdBrs: FD 500 kbit/s / 2 Mbit/s BRS, internal loop-back
  std FD      BRS len 12 DLC 9  OK
  std FD      BRS len 32 DLC 13  OK
  std FD      BRS len 64 DLC 15  OK
  std FD          len 64 DLC 15  OK
  ext FD      BRS len 20 DLC 11  OK
  std classic     len 8 DLC 8  OK
  DLC helpers OK
all frames OK
```

LD2 blinks slowly when every check passed, fast otherwise.

## Driver calls

`RCC_SetHseBypass`, `RCC_StartOsc`, `RCC_GetOscReady`, `RCC_SetKernelClock`,
`RCC_EnablePeriphClock`, `RCC_GetKernelClock`, `FDCAN_RequestInit`, `FDCAN_InitReady`,
`FDCAN_SetNominalTiming`, `FDCAN_Configure`, `FDCAN_SetDataTiming`, `FDCAN_SetStdFilter`,
`FDCAN_SetExtFilter`, `FDCAN_SetTestMode`, `FDCAN_LeaveInit`, `FDCAN_LengthToDlc`,
`FDCAN_DlcToLength`, `FDCAN_TryWrite`, `FDCAN_TryRead`, `FDCAN_RxFifoStatus`. Direct register
read (no API): `FDCAN_CONFIG->CKDIV`.
