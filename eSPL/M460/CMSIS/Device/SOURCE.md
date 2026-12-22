# Source - Nuvoton M460 device files

From the Nuvoton M460 BSP (m460bsp 3.00.005, git describe 3.00.005-28-gb4c00335), unmodified:

- `Include/` = `Library/Device/Nuvoton/m460/Include` (register headers, `system_m460.h`, `m460.h`)
- `Source/ARM/startup_m460.S`

Nuvoton Technology Corp., Apache-2.0 (SPDX line in each file, license text in `LICENSE.md`).

Not included: the GCC and IAR startup files of the BSP. Their vector tables have wrong entries
(CANFD1 and CANFD3 interrupt line 1, SPI4); use the Arm startup file, or correct the vector table
of your own startup file against the TRM interrupt table. The BSP `StdDriver` and
`system_m460.c` (which needs the StdDriver headers) are not needed and not included; the eSPL device header `../../Device/m460_device.h` is `m460.h` without its
StdDriver include block.
