# FDCAN_Normal

## Description

FDCAN1 on a real CAN bus at 500 kbit/s (classic frames), kernel clock HSE 24 MHz. Sends ID 0x321
every 100 ms with a 32-bit counter in bytes 0..3, prints every standard frame received (RX FIFO 0
interrupt, ring buffer to the main loop), and prints TEC / REC, the error state (active / warning
/ passive / BUS-OFF) and the last error code once a second and at every warning / passive /
bus-off interrupt. On bus-off it stops sending; pressing B1 starts the bus-off recovery (never
automatic).

## Hardware

- NUCLEO-G431RB plus a 3.3 V CAN transceiver (e.g. TJA1051T/3, MCP2562 with VIO = 3.3 V,
  SN65HVD230). FDCAN1_TX **PA12** (morpho CN10 pin 12) -> transceiver TXD, FDCAN1_RX **PA11**
  (morpho CN10 pin 14) <- transceiver RXD, transceiver standby / S pin to GND (normal mode),
  common GND. Check the pins against UM2505 before wiring.
- CANH / CANL to a bus with 120 Ohm termination at both ends and at least one other node at
  500 kbit/s (e.g. a USB-CAN adapter). Alone on the bus the board gets no ACK: TEC climbs to 128
  (error passive, LEC 3 = ACK error) and the TX FIFO fills (`txfull` counts).
- HSE crystal X3 (24 MHz) as fitted on MB1367. Without it the example prints `HSE not ready`
  and stops.
- Console: ST-LINK virtual COM port, 115200 8N1.

## Expected result

With a second node sending ID 0x100:

```
FDCAN_Normal: FDCAN1 PA11/PA12, 500 kbit/s, kernel clock HSE
RX 0x00000100 [8] 11 22 33 44 55 66 77 88
TEC 0 REC 0 active LEC 0 tx 10 txfull 0 rxlost 0 rxdrop 0
```

Alone on the bus (no ACK):

```
TEC 96 REC 0 warning LEC 3 tx 1 txfull 0 rxlost 0 rxdrop 0
TEC 128 REC 0 passive LEC 3 tx 1 txfull 0 rxlost 0 rxdrop 0
TEC 128 REC 0 passive LEC 3 tx 3 txfull 7 rxlost 0 rxdrop 0
```

The first frame (at 100 ms) is retransmitted at once after every ACK error, TEC + 8 each time, so
the warning and passive lines follow within about 1 ms of each other (the printed TEC can already
be higher than 96 in the first line). In error passive an ACK error no longer raises TEC: the node
stays at 128, never bus-off. The once-per-second line then shows 3 frames in the TX FIFO and
every further write refused (`txfull`).

After a short of CANH to CANL during transmission: `BUS-OFF: transmission stopped, press B1 to
start the recovery`, then after B1 `bus-off recovery started`. LED: 1 Hz blink while the main
loop runs.

## Driver calls

`RCC_SetHseBypass`, `RCC_StartOsc`, `RCC_GetOscReady`, `RCC_SetKernelClock`,
`RCC_EnablePeriphClock`, `RCC_GetKernelClock`, `RCC_GpioClockEnable`, `GPIO_StructInit`,
`GPIO_Init`, `FDCAN_RequestInit`, `FDCAN_InitReady`, `FDCAN_SetNominalTiming`,
`FDCAN_Configure`, `FDCAN_SetStdFilter`, `FDCAN_SetTestMode`, `FDCAN_LeaveInit`,
`FDCAN_ClearIrq`, `FDCAN_IrqEnable`, `FDCAN_IrqLineSelect`, `FDCAN_IrqLineEnable`,
`FDCAN_FastReadIrq`, `FDCAN_TryRead`, `FDCAN_ClearRxLost`, `FDCAN_TryWrite`, `FDCAN_Status`,
`NVIC_SetIrqPriority`, `NVIC_ClearPending`, `NVIC_Enable`, `NVIC_Disable`. Direct register read
(no API): `FDCAN_CONFIG->CKDIV`.
