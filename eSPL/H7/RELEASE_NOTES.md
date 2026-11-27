# eSPL STM32H7 release notes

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
