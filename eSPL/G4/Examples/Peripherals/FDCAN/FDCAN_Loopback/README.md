# FDCAN_Loopback

## Description

FDCAN1 in internal loop-back mode at 500 kbit/s (kernel clock HSE 24 MHz). Classic frames with
11-bit and 29-bit identifiers go through three acceptance filters (standard DUAL to FIFO 0,
standard MASK to FIFO 1, extended RANGE to FIFO 0); unknown IDs and remote frames are rejected.
Each received frame is compared with the sent one (ID, IDE, length, data, filter index); message
lost is checked at the end with `FDCAN_RxFifoStatus`.

## Hardware

NUCLEO-G431RB (HSE crystal X3 24 MHz fitted), no wiring: internal loop-back keeps FDCAN1_TX
recessive and no pin is configured. Runs on every G4 SKU (FDCAN1 exists on all). Console:
ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
FDCAN_Loopback: FDCAN1 internal loop-back, 500 kbit/s, kernel clock HSE
  std 0x00000123     -> FIFO 0 filter 0 len 8  OK
  std 0x00000456     -> FIFO 0 filter 0 len 3  OK
  std 0x000002A5     -> FIFO 1 filter 1 len 8  OK
  std 0x00000200     -> FIFO 1 filter 1 len 0  OK
  ext 0x18FF1234     -> FIFO 0 filter 0 len 8  OK
  std 0x000007FF     -> rejected  OK
  ext 0x00ABCDEF     -> rejected  OK
  std 0x00000123 RTR -> rejected  OK
all frames OK
```

LD2 blinks slowly (1 s) when every check passed, fast (100 ms) otherwise. Without the HSE
crystal the example stops with `FATAL status 7` (timeout) at the HSE wait.

## Driver calls

`RCC_SetHseBypass`, `RCC_StartOsc`, `RCC_GetOscReady`, `RCC_SetKernelClock`,
`RCC_EnablePeriphClock`, `RCC_GetKernelClock`, `FDCAN_RequestInit`, `FDCAN_InitReady`,
`FDCAN_SetNominalTiming`, `FDCAN_Configure`, `FDCAN_SetStdFilter`, `FDCAN_SetExtFilter`,
`FDCAN_SetTestMode`, `FDCAN_LeaveInit`, `FDCAN_TryWrite`, `FDCAN_TryRead`,
`FDCAN_RxFifoStatus`. Direct register read (no API): `FDCAN_CONFIG->CKDIV`.
