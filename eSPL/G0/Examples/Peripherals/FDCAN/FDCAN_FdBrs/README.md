# FDCAN_FdBrs

## Description

CAN FD in FDCAN1 internal loop-back: 500 kbit/s arbitration phase, 2 Mbit/s data phase with bit
rate switch. Sends FD frames of 12, 32 and 64 bytes with BRS, a 64-byte FD frame without BRS and a
classic frame, and compares ID, FDF, BRS, length, DLC and data. Transceiver delay compensation is
enabled (TDCO = data sample point); the header comment explains why a real bus at >= 1 Mbit/s
data rate needs it and that TDCO / TDCF follow the transceiver data sheet.

## Hardware

NUCLEO-G0B1RE, no wiring (internal loop-back, no pins). Kernel clock PCLK = HSI16 16 MHz.
Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
FDCAN_FdBrs: FD 500 kbit/s / 2 Mbit/s BRS, internal loop-back
  FD      BRS len 12 DLC 9  OK
  FD      BRS len 32 DLC 13  OK
  FD      BRS len 64 DLC 15  OK
  FD          len 64 DLC 15  OK
  classic     len 8 DLC 8  OK
all frames OK
```

LED: slow blink = all OK, fast blink = a check failed.

## Driver calls

`RCC_SetKernelClock`, `RCC_EnablePeriphClock`, `RCC_GetKernelClock`, `FDCAN_RequestInit`,
`FDCAN_InitReady`, `FDCAN_SetNominalTiming`, `FDCAN_Configure`, `FDCAN_SetDataTiming`,
`FDCAN_SetStdFilter`, `FDCAN_SetTestMode`, `FDCAN_LeaveInit`, `FDCAN_LengthToDlc`,
`FDCAN_TryWrite`, `FDCAN_TryRead`, `FDCAN_RxFifoStatus`.
