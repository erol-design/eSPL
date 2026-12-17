# eSPL STM32H7 release notes

## v0.4.0-dev, update (2026-12-17)

- ETH: `ETH_Stop` spends no further wait after its first time-out. With the PHY clock gone (cable
  pulled under transmit load) it blocked for several `poll_budget` periods.
- New `Examples`: `H735_SdUsbMsc` and `H735_SdBench` for STM32H735G-DK.

## v0.4.0-dev, update (2026-11-30)

- ETH: optional Tx checksum offload (`ETH_OFFLOAD_TX_CSUM`, IPv4 header and TCP / UDP / ICMP
  checksum inserted by the MAC) and Rx checksum offload (`ETH_OFFLOAD_RX_CSUM`, per-frame result
  with `ETH_RxGetCsum`). Both are off by default (new `ETH_Config.offload` field, zero keeps the
  previous behaviour). Tested on NUCLEO-H753ZI.
- ETH: `ETH_RxPoll` adds a memory barrier after reading the descriptor ownership bit.
- RCC: SPI kernel clock selector `RCC_SetSpiKernelSource`, `RCC_GetSpiKernelSource`,
  `RCC_GetSpiKernelClock` (SPI123, SPI45, SPI6 groups); refused while an SPI of the group runs.
  Tested on NUCLEO-H753ZI.
- CRC: `CRC_FeedBytes` writes whole 32-bit words when the input is not reversed (about 4 times
  faster); the result is unchanged.

## v0.4.0-dev, first public snapshot (2026-11-27)

- 38 driver modules (see README), FULL / FAST validation levels from a single source.
- Host-verified with register-model tests and mutation testing at FULL and FAST.
- Hardware tests on NUCLEO-H753ZI (silicon rev V): system, DMA, USART, SPI, I2C, CRC, IWDG / WWDG,
  RNG, RAMECC, FLASH, TIM, LPTIM, EXTI, RTC, HRTIM, FDCAN (internal loopback), ADC, DAC, COMP,
  VREFBUF, OPAMP, CRS and ETH were exercised on the board.
- Errata ES0392 reviewed and applied.

Known limitations: development snapshot, the API may still change.
QUADSPI, DLYB and FMC are host-verified only (no external memory on the test board).
SDMMC is new; it was exercised only on an STM32H735 board, not yet on a supported H743 / H753.
Some reset-based watchdog items, RAMECC error injection, risky FLASH operations (bank swap, RDP)
and CAN with an external transceiver are not hardware-tested.
