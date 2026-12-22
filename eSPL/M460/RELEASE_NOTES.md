# eSPL M460 release notes

## v0.1.0-dev, QSPI update (2026-12-22)

- QSPI now covers every mode of the hardware: master and slave; full duplex, receive-only, half
  duplex, 2-bit, 2-bit receive-only, dual, quad and TX DTR (new `QSPI_SetTransfer`;
  `QSPI_SetLines` is kept); 8..32 bit words (dual / quad: 8, 16, 24, 32), LSB first, byte
  reorder; select by program, automatic, or none (3-wire slave), either polarity; slave time-out
  with optional reset, TX underflow level, cut word and its bit count (`QSPI_ReadPartialBits`);
  new `QSPI_ResetFifo`. `QSPI_InitTypeDef` has eight new fields at its end (zero keeps the
  previous behaviour of the existing ones).
- Behaviour changes: `QSPI_Disable` answers `SPL_BUSY` while a slave is selected or a 3-wire
  slave is inside a word, `SPL_ERR_STATE` while PDMA requests are on, and `SPL_ERR_HW` when the
  unit stays busy after a cut word (recover with a module reset); `QSPI_Enable` on an enabled
  unit writes nothing; disabling empties the receive FIFO.
- Found on the board: a slave disabled inside a word keeps the unit busy, and the next master
  transfer never ends until a module reset; the receive-only BUSY flag drops when the receive FIFO
  is full (the TRM says it stays set).
- Board: 467 of 467 checks at FULL, 462 of 462 at FAST (no Ethernet cable in that run). Not
  shown on the chip: slave transfers with an external master, dual / quad slave, DTR timing.

## v0.1.0-dev, first public snapshot (2026-12-22)

- 31 driver modules for the Nuvoton M460 series (see README), FULL / FAST check levels from a
  single source.
- Host-verified with register-model tests and mutation testing at FULL and FAST; three
  independent CCL-2 audits and two external reviews, their findings fixed.
- Run on NuMaker-M467HJ: 448 of 448 checks at FULL, 443 of 443 at FAST. Tests that need external
  wiring or instruments (CAN bus, SD card, external memories, analog accuracy) are still open.
- Pre-release: the API may change before v0.1.0.
