# eSPL STM32G4 release notes

## v0.18.0 candidate, update (2026-12-22)

Defect fixes; the API is unchanged. Host-tested (FULL and FAST, mutation testing); not yet run
on a board.

- RCC: `RCC_StopOsc` / `RCC_DisablePll` refuse (`SPL_ERR_STATE`, no write) while the clock is
  on the MCO pin, on LSCO (LSI) or feeds the CRS (HSI48); `RTC_BackupDomainReset` /
  `RTC_BackupDomainFullReset` refuse while LSE still clocks a running peripheral or MCO / LSCO.
- FLASH: `FLASH_ClearFlags` / `FLASH_ClearEcc` read the status back; a flag still set is
  `SPL_ERR_HW` (was `SPL_OK`).
- DMA: `DMA_Enable(ch, 1)` reads EN back (`SPL_ERR_HW` when the hardware did not take it, e.g.
  with a stale transfer error flag at the FAST level); `DMA_Enable(ch, 0)` returns `SPL_BUSY`
  while EN is still set, as `DMA_DeInit`.
- EXTI: `EXTI_ClearPending` reads back the register it wrote for lines 32..42.
- USART: the baud divider is the one whose rate is nearest to the request.
- HRTIM: `HRTIM_ForceOutput` on output 2 with dead time on returns `SPL_ERR_STATE` (the
  hardware ignores it); force output 1 instead.
- RTC: `RTC_GetTimeDate` returns `SPL_ERR_HW` for the forbidden weekday code 0.
- `Docs/API.md` regenerated.

## v0.18.0 candidate, update (2026-12-17)

- Fix in the CMSIS startup files: vector table entries that the ST files leave empty or misplace
  although the device header defines the interrupt. STM32G471: FDCAN1, FDCAN2, TIM20; STM32G411:
  COMP4; STM32G4A1 (Arm startup): AES. See `CMSIS/Device/SOURCE.md`.
- LPTIM header: the recommended sequence with interrupts was wrong (it ended in `SPL_ERR_STATE`);
  polling and interrupt sequences are now described separately. No code change.
- TAMP and USART caller notes corrected; `Docs/API.md` regenerated.
- New `Examples/Peripherals`: 62 examples that cover every driver module, with Keil projects and
  CMake. Built only, not yet run on a board.

## v0.18.0 candidate, package update (2026-11-17)

- MIT license file and `SPDX-License-Identifier: MIT` in every source; third-party notices and
  CMSIS license texts.
- Umbrella header `stm32g4_spl.h`; CMake integration (`espl::g4`, `espl::g4_startup`, 12 devices,
  FULL / FAST) with an example Arm GCC toolchain file; `Examples/G431_Template` builds through it.
- API reference `Docs/API.md`; every public status API documents its `Caller:` duty.
- Comments are English.
- Fix: on STM32G411xC the backup register functions accepted index 16..31 although the CMSIS TAMP
  register block declares 16 registers; the limit is now `RTC_BKP_COUNT` (16 on G411xC, unchanged
  on the other devices).
- Fix: 16-bit SPI data register access no longer triggers the Arm GCC strict-aliasing warning.

## v0.18.0 candidate (2026-11-16)

- Added parameter, state and size checks: LPTIM / HRTIM period shrink without preload, TIM dead
  time 0 with complementary outputs, SPI DMA start while busy, SPI CRC error and I2C PEC error on
  the receive / completion services, stale TIM update flag, I2C target address acknowledge, USART
  data mask with parity.
- Compile-time checks for driver tables against CMSIS device sizes (NVIC, DMA, FDCAN, ADC, RCC,
  RTC and others).
- Hardware tests repeated on NUCLEO-G431RB and NUCLEO-G474RE at FULL and FAST: all automated
  steps pass (HRTIM on G474 only).

Known limitations: pre-release. I2C, SPI, QSPI, SAI and FMC are host-verified only, not
hardware-tested. Manual steps (button, oscilloscope, second CAN node) not yet run.
USB and UCPD are not part of this library.

## v0.18.0-dev (2026-11-15)

- 33 driver modules with FULL / FAST validation levels from a single source.
- Validation level tags on every public status API header.
- Hardware tests passed on NUCLEO-G431RB and on an STM32G474 board for the tested modules.
- Errata ES0430 / ES0431 Rev 10 and ES0523 Rev 7 reviewed and applied.
- Arm CMSIS Core included under `CMSIS/Core`.
- `Examples/G431_Template`: 170 MHz, LED and virtual COM port template, Keil and CMake / Arm GCC.

Known limitations: pre-release; not every API is hardware-verified. HRTIM is not hardware-tested.
USB and UCPD are not part of this library.
