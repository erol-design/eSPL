# eSPL STM32H7

C99 peripheral driver library for the STM32H7 family (single-core STM32H743 / H753, Cortex-M7),
built on ST CMSIS Device (cmsis_device_h7 v1.10.7) and Arm CMSIS Core 5.6 (both included under
`CMSIS/`). It follows the classic Standard Peripheral Library naming style (`GPIO_Init`,
`USART_TryRead`, `FDCAN_TryWrite`) but is an independent implementation, not source-compatible
with ST SPL or HAL.

- No RTOS, no dynamic memory, non-blocking APIs
- Every status-returning API returns `SPL_Status`
- File prefix `stm32h7_`; include the header of each module you use

Version: **v0.4.0-dev** (development snapshot, pre-release). See [RELEASE_NOTES.md](RELEASE_NOTES.md).

## Modules

PWR, RCC (with kernel clock selectors), FLASH (latency, ECC, program / erase), GPIO, SYSCFG,
DBGMCU, NVIC/SysTick, L1 cache, MPU, DMA1/2 + DMAMUX1, BDMA + DMAMUX2, MDMA, USART/UART/LPUART,
SPI, I2C, CRC, IWDG, WWDG, RNG, RAMECC, TIM, LPTIM, EXTI, RTC, HRTIM, FDCAN, ADC, DAC, COMP,
VREFBUF, OPAMP, QUADSPI, DLYB, FMC (SDRAM / SRAM / NOR), SDMMC, CRS, ETH (MAC + DMA descriptors).

Not included: USB device stack (see `eSPL/USB`), MDIOS, NAND,
IrDA / smartcard / LIN modes of USART, I2S mode of SPI, SMBus, eMMC, and the peripherals CEC,
CRYP, HASH, DCMI, DFSDM, DMA2D, LTDC, JPEG, HSEM, SAI, SPDIFRX, SWPMI.

## Devices

Builds for STM32H743xx (use the same define for STM32H753). Silicon revisions X, V and T are
supported; revision Y is refused at compile time. Dual-core devices (H745 / H755) and the
H72x / H73x line are not supported.

## Adding eSPL to a project

1. Add the `Src/*.c` files you need. `Src/stm32h7_check.c` must be compiled and linked exactly once.
2. Add the CMSIS startup file from `CMSIS/Device/Source/startup/{arm,gcc,iar}` and
   `CMSIS/Device/Source/system_stm32h7xx_singlecore.c`.
3. Include paths: `eSPL/H7/Inc`, `eSPL/H7/Private`, `eSPL/H7/CMSIS/Device/Include`,
   `eSPL/H7/CMSIS/Core/Include`.
4. Define the device and the silicon revision of your part (read DBGMCU_IDC REV_ID):

```c
-DSTM32H743xx
-DSPL_H7_SILICON_REV=0x2003U   /* 0x2001U rev X, 0x2003U rev V, 0x2007U rev T */
```

5. Optionally select the validation level for the whole build (default FULL):

```c
-DSPL_CHECK_LEVEL=0   /* SPL_CHECK_FULL */
-DSPL_CHECK_LEVEL=2   /* SPL_CHECK_FAST */
```

All translation units must use the same level; a mixed build does not link. Each public API
documents which checks remain at FAST and what the caller must do that the code does not check.

With clang the CMSIS device header raises `-Wunknown-attributes` (GCC `optimize` attribute);
add `-Wno-unknown-attributes` if you build with `-Werror`.

## Examples

[`Examples`](Examples): microSD card as a USB disk and an SD card / FatFs test, both for STM32H735G-DK. USB device and
lwIP examples for NUCLEO-H753ZI are in `eSPL/USB/Examples` and `eSPL/LAN/Examples`.

## Toolchains

Keil MDK with Arm Compiler 6.22 (primary), clang (Arm target). Other compilers are not tested.

## Notes

- Fault handlers belong to the application; the CMSIS startup handlers are weak endless loops.
- Cache coherency for DMA buffers (D-cache clean / invalidate) is the caller's duty; see the
  caller notes in the DMA, MDMA, BDMA, ETH and SDMMC headers.
- Silicon errata ES0392 were reviewed; driver-relevant workarounds are implemented in the code and
  noted in the API headers.
- Some source comments refer to internal design documents that are not published, and some
  comments are still in Turkish (ASCII); they will be translated.

## License

MIT (`LICENSE`). `CMSIS/Core` (Arm) and `CMSIS/Device` (ST) are third-party code under
Apache-2.0 (`THIRD_PARTY_NOTICES.md`).
