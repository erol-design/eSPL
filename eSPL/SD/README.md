# eSPL SD

SD memory card layer for the STM32H7, on top of the SDMMC driver `eSPL/H7/Inc/stm32h7_sdmmc.h`.

| Path | Content |
|---|---|
| `stm32h7/sd_card.c/.h` | Card identification, block read / write with the internal DMA, card status and card information |

Supported: SDSC, SDHC and SDXC cards, 4-bit bus, up to 25 MHz, or 50 MHz (high speed) if the card supports it.
Not supported: SPI mode, UHS (1.8 V), SDIO, MMC / eMMC, password lock.

For the Nuvoton M467 use `eSPL/M467/SDH` instead.

## Use

1. Add `sd_card.c`, `stm32h7_sdmmc.c`, `stm32h7_cache.c` and the RCC and GPIO drivers to the project.
2. Set up the clock, reset and pins of the SDMMC instance, with pull-ups on CMD and D0 to D3.
3. Fill in `SD_Port` (instance, kernel clock, data clock, millisecond counter) and call `SD_Init`.
4. Use `SD_ReadBlocks` and `SD_WriteBlocks`. They wait until the transfer has finished; the wait is bounded.

Buffers must be word aligned and in memory that the DMA of the instance can reach. With the D-cache on, set
`SD_Port.cache = 1` and use buffers aligned to 32 bytes whose size is a multiple of 32.

An error is returned to the caller; there is no retry. After `SD_ERR_STATE` reset the SDMMC instance and call `SD_Init`.

## File system

FatFs is in `resources/ThirdParty/fatfs/0.16-espl`: version R0.16 with the patches of its author and eSPL fixes. Copy
`ffconf.h` to your project and set the options there.

On the STM32H7 the application writes the FatFs disk functions (`disk_initialize`, `disk_status`, `disk_read`,
`disk_write`, `disk_ioctl`) with the `SD_*` calls; `eSPL/H7/Examples/H735_SdBench/main.c` contains a working set. FatFs may pass buffers that do not meet the alignment rule above;
copy those through an aligned buffer. `source/diskio.c` is only the template of the FatFs author, do not compile it
unchanged. For the M467 these functions are in `eSPL/M467/SDH/Src/m460_sd_diskio.c`.

## Status

Pre-release. Run on an STM32H735G-DK board with a 16 GB SDHC card. Not yet run on the STM32H743 / H753, which this
package supports.

## License

MIT (repository `LICENSE`). FatFs has its own BSD-style license (`resources/ThirdParty/fatfs/0.16-espl/LICENSE.txt`).
