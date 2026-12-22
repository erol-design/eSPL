# eSPL M460 release notes

## v0.1.0-dev, first public snapshot (2026-12-22)

- 31 driver modules for the Nuvoton M460 series (see README), FULL / FAST check levels from a
  single source.
- Host-verified with register-model tests and mutation testing at FULL and FAST; three
  independent CCL-2 audits and two external reviews, their findings fixed.
- Run on NuMaker-M467HJ: 448 of 448 checks at FULL, 443 of 443 at FAST. Tests that need external
  wiring or instruments (CAN bus, SD card, external memories, analog accuracy) are still open.
- Pre-release: the API may change before v0.1.0.
