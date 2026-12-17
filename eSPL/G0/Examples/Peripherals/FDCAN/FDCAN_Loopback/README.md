# FDCAN_Loopback

## Description

FDCAN1 in internal loop-back mode at 500 kbit/s. Sends classic frames with 11-bit and 29-bit
identifiers through a dual, a mask and a range filter and checks for every frame the RX FIFO it
lands in, the matched filter index, the length and the data; two frames with unknown IDs must be
rejected. Shows the full bring-up order and an explicit nonmatch (reject) policy.

## Hardware

NUCLEO-G0B1RE, no wiring (internal loop-back keeps FDCAN_TX recessive; no pins are configured).
Kernel clock PCLK = HSI16 16 MHz: accurate enough for loop-back, not for a real bus (see
FDCAN_Normal). Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

```
FDCAN_Loopback: FDCAN1 internal loop-back, 500 kbit/s
  std 0x00000123 -> FIFO 0 filter 0 len 8  OK
  std 0x00000456 -> FIFO 0 filter 0 len 3  OK
  std 0x000002A5 -> FIFO 1 filter 1 len 8  OK
  std 0x00000200 -> FIFO 1 filter 1 len 0  OK
  ext 0x18FF1234 -> FIFO 0 filter 0 len 8  OK
  std 0x000007FF -> rejected  OK
  ext 0x00ABCDEF -> rejected  OK
all frames OK
```

LED: slow blink = all OK, fast blink = a check failed.

## Driver calls

`RCC_SetKernelClock`, `RCC_EnablePeriphClock`, `RCC_GetKernelClock`, `FDCAN_RequestInit`,
`FDCAN_InitReady`, `FDCAN_SetNominalTiming`, `FDCAN_Configure`, `FDCAN_SetStdFilter`,
`FDCAN_SetExtFilter`, `FDCAN_SetTestMode`, `FDCAN_LeaveInit`, `FDCAN_TryWrite`, `FDCAN_TryRead`,
`FDCAN_RxFifoStatus`.
