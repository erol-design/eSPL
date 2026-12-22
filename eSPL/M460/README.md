# eSPL M460

C99 peripheral driver library for the Nuvoton NuMicro M460 series (Cortex-M4F; reference part
M467KJHAN, bench board NuMaker-M467HJ; other parts are not checked yet). Written from zero
with the eSPL method; it does not use and is not source-compatible with the Nuvoton BSP
StdDriver. The Nuvoton register headers and Arm CMSIS Core are included under `CMSIS/`.

- No RTOS, no dynamic memory, no state kept between calls
- Every status-returning API returns `SPL_Status` (`../Common/Inc/spl_status.h`)
- No API waits for an event: a flag that is not there yet is `SPL_BUSY` or `SPL_WOULD_BLOCK`
  and the caller polls with its own time bound
- File prefix `m460_`; include the header of each module you use

Version: **v0.1.0-dev** (first public snapshot, pre-release). See
[RELEASE_NOTES.md](RELEASE_NOTES.md).

## Modules

| Module | Header | Covers |
|---|---|---|
| SYS | `Inc/m460_sys.h` | register lock, reset flags, peripheral reset, pin function |
| CLK | `Inc/m460_clk.h` | oscillators, PLL, system clock switch with flash cycles, peripheral and kernel clocks |
| GPIO | `Inc/m460_gpio.h` | pin configuration, latch write / toggle, atomic pin write, pin interrupts |
| UART | `Inc/m460_uart.h` | asynchronous frames, non-blocking byte I/O, status flags, interrupt enables |
| PDMA | `Inc/m460_pdma.h` | one block per start, memory or peripheral request, stop, time-out, priority |
| TIMER | `Inc/m460_timer.h` | one-shot, repeat, free run, period calculation, interrupt, EADC / PDMA trigger |
| WDT | `Inc/m460_wdt.h` | watchdog and window watchdog: start, feed, stop, reset cause |
| FMC | `Inc/m460_fmc.h` | APROM page erase, 32 / 64-bit program, unique id |
| SPI | `Inc/m460_spi.h` | SPI0..SPI10 master / slave, FIFO, events, PDMA requests |
| CANFD | `Inc/m460_canfd.h` | CANFD0..CANFD3 classic and FD, filters, FIFOs, error state |
| EQEI | `Inc/m460_eqei.h` | EQEI0..EQEI3 quadrature position, index, compare, speed latch |
| I2C | `Inc/m460_i2c.h` | I2C0..I2C4 master, one event per call, polled or by interrupt |
| SPIM | `Inc/m460_spim.h` | serial memory: command frames, DMA, memory mapped read with cache |
| QSPI | `Inc/m460_qspi.h` | QSPI0, QSPI1 master / slave: 1, 2, 4 lines, 2-bit, half duplex, receive-only, TX DTR, 8..32 bits, LSB first, byte reorder, automatic select, slave time-out, FIFO, events, PDMA |
| RTC | `Inc/m460_rtc.h` | calendar, alarm, tick, compensation, spare registers; LXT or LIRC |
| EADC | `Inc/m460_eadc.h` | EADC0..2 calibration, sample modules, triggers, averaging, interrupts, PDMA |
| CRC | `Inc/m460_crc.h` | 8, 16, 32 bit checksums with free polynomial |
| EMAC | `Inc/m460_emac.h` | RMII MAC with DMA rings, MDIO, IEEE 1588 time, time stamps, PPS |
| HSUSBD | `Inc/m460_hsusbd.h` | high-speed USB device controller at packet level |
| EPWM | `Inc/m460_epwm.h` | EPWM0, EPWM1: complementary pairs, dead time, brake, capture |
| BPWM | `Inc/m460_bpwm.h` | BPWM0, BPWM1: six PWM channels on one counter, capture |
| ECAP | `Inc/m460_ecap.h` | ECAP0..3: three capture inputs on a 24-bit counter |
| DAC | `Inc/m460_dac.h` | DAC0, DAC1: 12 and 8 bits, triggers, PDMA, group update |
| ACMP | `Inc/m460_acmp.h` | ACMP0..ACMP3: divider, hysteresis, filter, edge interrupt |
| I2S | `Inc/m460_i2s.h` | I2S0, I2S1: master, slave, Philips / MSB / LSB / PCM, PDMA |
| UUART | `Inc/m460_uuart.h` | USCI0 as UART: 6..13 bits, parity, flow control, PDMA |
| USPI | `Inc/m460_uspi.h` | USCI0 as SPI: master, slave, 4..16 bits, one or two data lines, PDMA |
| UI2C | `Inc/m460_ui2c.h` | USCI0 as I2C master: write, read, repeated START |
| USBD | `Inc/m460_usbd.h` | full-speed USB device at packet level: endpoint 0, bulk, interrupt, VBUS, suspend |
| SDH | `Inc/m460_sdh.h` | SD card host at command level: commands, responses, data blocks by DMA |
| PSIO | `Inc/m460_psio.h` | programmable serial I/O: four slot controllers, eight pins |

The one mandatory hardware wait is a short fixed delay in EMAC (at least 2 us, before a MAC
register write that may repeat a write; TRM 6.24). No other driver has a delay loop.

## Rules that differ from the vendor drivers

- The register lock (`SYS_REGLCTL`) is opened and closed by the application only; a driver that
  needs it reports `SPL_ERR_STATE` (FULL) or `SPL_ERR_HW` from its read-back (every level).
- The caller states frequencies; the driver checks them against the TRM limits and never touches
  `SystemCoreClock`.
- Write-1-to-clear registers are written with the mask only.

## Minimal use (console on UART0)

```c
#include "m460_sys.h"
#include "m460_clk.h"
#include "m460_gpio.h"
#include "m460_uart.h"

SPL_Status board_console_init(void)
{
    UART_InitTypeDef cfg = {12000000U, 115200U, 8U, UART_PARITY_OFF, 1U};
    SPL_Status st;

    /* The UART runs from HIRC 12 MHz. */
    st = CLK_UartClockConfig(0U, CLK_UART_CLOCK_HIRC, 1U);
    if (st == SPL_OK) { st = CLK_EnablePeripheralClock(CLK_PERIPH_UART0); }
    if (st == SPL_OK) { st = SYS_SetPinFunction(SYS_PORT_B, 12U, 6U); } /* UART0_RXD */
    if (st == SPL_OK) { st = SYS_SetPinFunction(SYS_PORT_B, 13U, 6U); } /* UART0_TXD */
    if (st == SPL_OK) { st = UART_Init(UART0, &cfg); }
    return st;
}
```

## Build

- Sources: `Src/*.c`
- Include paths: `Inc`, `Private` (needed by `Src/*.c` only), `Device`, `CMSIS/Device/Include`,
  `CMSIS/Core/Include`
- Startup: `CMSIS/Device/Source/ARM/startup_m460.S` (Arm Compiler 6). The BSP's GCC and IAR
  startup files are not included: their vector tables have wrong entries (see
  `CMSIS/Device/SOURCE.md`).
- The application provides `SystemInit` (called by the startup file before `__main`; at least
  the FPU access for a hard-float build: `SCB->CPACR |= (3UL << 20) | (3UL << 22);`) and
  `uint32_t ProcessHardFault(uint32_t lr, uint32_t msp, uint32_t psp)` (called by the default
  HardFault handler). The BSP `system_m460.c` is not used: it needs the BSP StdDriver headers.
  The library never reads or writes `SystemCoreClock`.
- CPU: `-mcpu=cortex-m4 -mthumb -mfloat-abi=hard -mfpu=fpv4-sp-d16`
- Check level: `-DSPL_CHECK_LEVEL=0` (FULL, default) or `=2` (FAST); the whole image uses one
  level. Range, identifier, mask and pin ownership checks stay at FAST.

The family folder and the shared `Common` folder must sit side by side: `Inc/m460_status.h`
includes `../../Common/Inc/spl_status.h` by a relative path.

```text
<root>/M460/Inc  Private  Src  Device  CMSIS
<root>/Common/Inc
```

## Status

Host-tested (register models, FULL and FAST, mutation testing), built warning-free with Arm
Compiler 6 and arm-none-eabi-gcc, and run on a NuMaker-M467HJ board for what the board can show
without external wiring (2026-12-22: 467 of 467 checks at FULL, 462 of 462 at FAST; that run had
no Ethernet cable, so three EMAC link tests did not run). Not yet
shown on the chip: a real CAN bus, an SD card, external memories on SPIM / QSPI, analog accuracy,
and edges below 1 us.

## License

MIT (`LICENSE`), except the third-party files listed in `THIRD_PARTY_NOTICES.md`.
