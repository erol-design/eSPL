# eSPL M467 release notes

## Development snapshot, first public version (2026-12-17)

- Nuvoton M460 BSP `v3.00.005-28-gb4c00335` with eSPL fixes 0001 to 0084: time-out and error
  results that the vendor code dropped, argument and range checks, interrupt flag handling,
  clock and divider calculation, CAN FD, USB device (full speed and high speed), SD host and others.
- New Ethernet MAC driver `m460_eth` and SD card wrapper `m460_sd` with a FatFs disk I/O layer.
- `Examples/M467_Template`: 200 MHz, LED and UART console start project for NuMaker-M467HJ (Keil).
- Host-tested with register models. On NuMaker-M467HJ the paths used for SYS, CLK, FMC, WDT / WWDT,
  GPIO, PDMA, CRC, UART, EADC, ACMP, RTC, USBD / HSUSBD and EMAC passed.

Known limitations: development snapshot, the API may still change. Only partly exercised on the
board: TIMER / TPWM, DAC, SPI / QSPI, SPIM, CANFD, I2C, EPWM / BPWM, ECAP / EQEI, SDH. Not tested:
SD card read / write, SPIM PSRAM, a CAN bus with a second node, SPI / QSPI data loopback.
