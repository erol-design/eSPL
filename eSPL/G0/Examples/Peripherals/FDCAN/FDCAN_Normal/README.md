# FDCAN_Normal

## Description

FDCAN1 on a real CAN bus at 500 kbit/s (classic frames). Sends ID 0x321 every 100 ms with a
32-bit counter in bytes 0..3, prints every standard frame received (RX FIFO 0 interrupt), and
prints TEC / REC, the error state (active / warning / passive / BUS-OFF) and the last error code
once a second. On bus-off it stops sending; pressing B1 starts the bus-off recovery (never
automatic).

## Hardware

- NUCLEO-G0B1RE plus a 3.3 V CAN transceiver (e.g. TJA1051T/3, MCP2562 with VIO = 3.3 V,
  SN65HVD230). FDCAN1_TX **PB9** (Arduino D14, CN5 pin 9) -> transceiver TXD, FDCAN1_RX **PB8**
  (Arduino D15, CN5 pin 10) <- transceiver RXD, transceiver standby / S pin to GND (normal mode),
  common GND.
- CANH / CANL to a bus with 120 Ohm termination at both ends and at least one other node at
  500 kbit/s (e.g. a USB-CAN adapter). Alone on the bus the board gets no ACK: TEC climbs to 128
  (error passive, LEC 3 = ACK error) and the TX FIFO fills (`txfull` counts).
- **Clock:** the FDCAN kernel clock is HSE; CAN needs an accurate clock (HSI16 drifts -1..+1 %
  over 0..85 C, -2..+1.5 % over -40..125 C; 500 kbit/s with these settings needs below 0.5 % per
  node). NUCLEO-G0B1RE has no HSE crystal fitted by default. Either route the 8 MHz ST-LINK MCO to
  PF0-OSC_IN (board change, UM2324 6.7.2: SB17 ON, SB25 and SB27 OFF, R33 / R34 off; HSE bypass
  mode; default macros `EX_HSE_BYPASS 1`, `EX_HSE_HZ 8000000`) or fit crystal X3 (UM2324 6.7.2:
  SB25 / SB27 OFF, R33 / R34 and C24 / C25 fitted, SB17 OFF) and build with `EX_HSE_BYPASS=0` and
  its frequency (a multiple of 8 MHz). Without HSE the example prints `HSE not ready` and stops.
- Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

With a second node sending ID 0x100:

```
FDCAN_Normal: FDCAN1 PB8/PB9, 500 kbit/s, kernel clock HSE
RX 0x00000100 [8] 11 22 33 44 55 66 77 88
TEC 0 REC 0 active LEC 0 tx 10 txfull 0 rxlost 0 rxdrop 0
```

Alone on the bus (no ACK): `TEC 128 REC 0 passive LEC 3 ... txfull` rising. LED: 1 Hz blink while
the main loop runs.

## Driver calls

`RCC_SetHseBypass`, `RCC_StartOsc`, `RCC_GetOscReady`, `RCC_GpioClockEnable`, `GPIO_Init`,
`RCC_SetKernelClock`, `RCC_EnablePeriphClock`, `RCC_GetKernelClock`, `FDCAN_RequestInit`,
`FDCAN_InitReady`, `FDCAN_SetNominalTiming`, `FDCAN_Configure`, `FDCAN_SetStdFilter`,
`FDCAN_LeaveInit`, `FDCAN_ClearIrq`, `FDCAN_IrqEnable`, `FDCAN_IrqLineSelect`,
`FDCAN_IrqLineEnable`, `FDCAN_FastReadIrq`, `FDCAN_TryRead`, `FDCAN_ClearRxLost`,
`FDCAN_TryWrite`, `FDCAN_Status`, `NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`,
`NVIC_Disable`.
