# Peripheral examples - several scenarios per driver

The ST Standard Peripheral Library layout for eSPL G0: one folder per module, one folder per
example, each example a `main.c` and a `README.md` (description, hardware, expected console
output, driver calls). Fifty-three examples cover every driver module of `Inc/`. They complement
`../Basic` (one short introductory program per driver): an example here does not repeat a Basic
one.

```
Peripherals/
  <MODULE>/<MODULE>_<Scenario>/main.c       example code
  <MODULE>/<MODULE>_<Scenario>/README.md    what it does, wiring, expected result
  <MODULE>/<MODULE>_<Scenario>/<name>.uvprojx   Keil project
  Peripherals.uvmpw                         Keil workspace with every project
  CMakeLists.txt                            CMake: every example folder is one image
```

All examples use the board helpers of `../Basic/ex_board.c` (1 ms tick, LED, button, console)
and its three habits: caller duties first, no driver waits (`EX_WAIT` with a time bound), every
status checked (`EX_CHECK`, errors stop visibly in `Ex_Fatal`). See `../Basic/README.md`.

## Board

NUCLEO-G0B1RE (STM32G0B1RETx): LED LD4 PA5, button B1 PC13, console USART2 PA2 / PA3 on the
ST-LINK virtual COM port (115200 8N1), LSE 32.768 kHz fitted, no HSE crystal by default. Wiring
is one jumper or none for most examples; each README names the pins.

Every example builds on every G0 SKU. An example whose peripheral the selected SKU lacks
(`SPL_G0_HAS_*`, missing instances such as TIM2 or LPUART1) builds a short stub that prints
"needs a SKU with ..." and stops. AES and RNG are not on the G0B1: those two need a
G041 / G061 / G081 / G0C1 board (build with `-DESPL_G0_DEVICE=STM32G0C1xx` or similar, adapt the
pin macros in `../Basic/ex_board.h` to the board).

## Index

| Module | Example | What it shows | Wiring |
|---|---|---|---|
| ADC | `ADC_DmaScan` | Scan PA0, PA1, temperature sensor, VREFINT; circular DMA; averages, VDDA | PA0, PA1 |
| ADC | `ADC_Temperature` | Die temperature with TS_CAL1 / TS_CAL2, VDDA correction, 16x oversampling | - |
| ADC | `ADC_TimerTrigger` | TIM3 TRGO 1 kHz sampling, DMA half / complete buffers, min / mean / max | PA0 |
| ADC | `ADC_AnalogWatchdog` | Analog watchdog window on PA0, LED on outside the window | pot on PA0 |
| AES | `AES_EcbCbc` | NIST SP 800-38A ECB and CBC encrypt / decrypt vectors, key derivation | G0C1-class board |
| AES | `AES_Ctr` | NIST SP 800-38A CTR vectors, counter advance check | G0C1-class board |
| CEC | `CEC_Ping` | HDMI-CEC polling of logical addresses 0..14, ACK / NACK report | PB10 to CEC line |
| COMP | `COMP_Threshold` | COMP1 PA1 vs 1/2 VREFINT, hysteresis, output pin, EXTI interrupt | pot on PA1 |
| CRC | `CRC_Polynomials` | CRC-8, CRC-16/MODBUS, CRC-16/CCITT check values | - |
| CRS | `CRS_Hsi48Trim` | HSI48 measured and auto-trimmed against LSE | - |
| DAC | `DAC_DmaSine` | 1 kHz sine table by circular DMA, TIM6 trigger | scope on PA4 |
| DAC | `DAC_WaveGeneration` | Built-in triangle / noise generator, button switches | scope on PA4 |
| DBGMCU | `DBGMCU_DeviceId` | DEV_ID / REV_ID, flash size, UID; IWDG and timer frozen in debug halt | - |
| DMA | `DMA_Circular` | Console RX by circular DMA, half / complete interrupts, overwrite report | - |
| DMAMUX | `DMAMUX_RequestGenerator` | TIM14 compare triggers request generator; DMA feeds TIM2 CCR1 (LED breathes) | - |
| EXTI | `EXTI_RisingFalling` | Both edges, press / release told apart, debounce, press duration | - |
| FDCAN | `FDCAN_Loopback` | Internal loop-back, 11 / 29-bit IDs, dual / mask / range filters, reject | - |
| FDCAN | `FDCAN_FdBrs` | CAN FD 64-byte frames with bit-rate switch (2 Mbit/s), TDC | - |
| FDCAN | `FDCAN_Normal` | Real bus 500 kbit/s, RX interrupt, error counters, manual bus-off recovery | transceiver PB8 / PB9, HSE |
| FDCAN | `FDCAN_FastPath` | Classic CAN hot path (`stm32g0_fast.h`) in the interrupt, sequence check | - |
| FLASH | `FLASH_OptionBytes` | Option register decoded (read only), geometry, ECC event | - |
| FLASH | `FLASH_DataLog` | Append-only record log in one page, newest record search, erase when full | - |
| GPIO | `GPIO_FastToggle` | `GPIO_Write` vs `GPIO_FastSet` / `GPIO_FastReset`, cycles measured | scope on PA8 (optional) |
| I2C | `I2C_MasterSlave` | I2C1 controller to I2C2 target on one board, polled | PB8-PB10, PB9-PB11 |
| I2C | `I2C_Eeprom24C` | 24Cxx page write, bounded ACK polling, read-back compare | 24C02 on PB8 / PB9 |
| IWDG | `IWDG_Window` | Window mode; an early refresh resets; reset cause printed | - |
| LPTIM | `LPTIM_PwmLse` | 1024 Hz PWM from LSE, duty steps | scope on PA0 |
| LPTIM | `LPTIM_StopWakeup` | Stop 1 wake-up by LPTIM1 on LSI, console drained and restored | - |
| MPU | `MPU_NullPointerGuard` | No-access region at 0x0, NULL read faults, HardFault reports PC / LR | - |
| NVIC | `NVIC_Priorities` | Preemption, pending and equal-priority order checked by a trace | - |
| PWR | `PWR_StopWakeup` | Stop 1, wake by RTC wake-up timer or button, wake source printed | - |
| PWR | `PWR_Pvd` | PVD_IN on PB7, interrupt on both edges | pot on PB7 |
| RCC | `RCC_ClockSwitch` | HSI16 /1, /4, PLL 64 MHz, LSI; flash latency order, SysTick / console re-init | - |
| RNG | `RNG_Random` | 48 MHz RNG clock, 20 000 bits, monobit test, seed / clock errors visible | G0C1-class board |
| RTC | `RTC_Alarm` | Alarm B every second, alarm A every 10 s, interrupts | - |
| RTC | `RTC_WakeupTimer` | 1 s wake-up from Stop 1, shadow register resync | - |
| RTC | `RTC_TimestampTamper` | Timestamp on PC13, tamper on PA0 erases backup registers | PA0 to GND (tamper) |
| SPI | `SPI_DmaLoopback` | SPI2 16-bit frames by DMA both ways, start / stop order | PB15 to PB14 |
| SPI | `SPI_FlashJedecId` | SPI NOR flash: wake, JEDEC ID, status, read (read only) | flash on SPI1, CS PB0 |
| SYSCFG | `SYSCFG_InterruptLines` | Memory map at 0, CFGR2 locks, ITLINE register for shared EXTI vector | - |
| TIM | `TIM_InputCapture` | TIM3 measures frequency and duty of a TIM1 PWM, checked | PA8 to PA6 and PA7 |
| TIM | `TIM_OnePulse` | Button-triggered single pulse with delay, BUSY while running | - |
| TIM | `TIM_Encoder` | x4 quadrature encoder with simulated input, wrap checked | PB4-PA6, PB5-PA7 |
| TIM | `TIM_ComplementaryPwm` | TIM1 CH1 / CH1N, dead time, break input, manual re-enable | PA6 to GND (break) |
| TIM | `TIM_OutputCompareToggle` | Four frequencies from one counter in toggle mode, counted | scope on PA6/PA7/PB0/PB1 |
| UCPD | `UCPD_SinkAttach` | Type-C sink attach / detach, orientation, Rp current | Type-C breakout PA8 / PB15 |
| USART | `USART_InterruptRing` | RX interrupt ring buffer, overrun and drop shown | - |
| USART | `USART_DmaTxRx` | USART1 loop-back, TX and RX by DMA | PC4 to PC5 |
| USART | `USART_LpuartLse` | LPUART1 on LSE at 4800 Bd (9600 is excluded by ES0548 2.13.1) | PC1 to PC0 |
| USART | `USART_Rs485` | Hardware driver-enable on PB3, DE timing sampled | PC4 to PC5 |
| USART | `USART_AutoBaud` | Auto baud rate detection from a typed `U` | - |
| VREFBUF | `VREFBUF_Reference` | VREF+ measured; 2.048 / 2.5 V buffer only with a free VREF+ pin | - |
| WWDG | `WWDG_EarlyWakeup` | Window refresh, early wakeup interrupt before the reset | - |

Basic examples (`../Basic`) cover the simple case of GPIO, EXTI, USART, RCC, TIM (PWM, update
interrupt), ADC, DAC, DMA, CRC, SPI, I2C, IWDG, RTC and FLASH.

Not covered, with reason: MCO / LSCO output (the RCC driver has no MCO API), DMAMUX
synchronisation (no meaningful single-board scenario), USART half-duplex, CRC by DMA.

## Building (CMake + Arm GCC)

```sh
cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../cmake/arm-none-eabi-gcc.cmake
cmake --build build                         # every example
cmake --build build --target TIM_Encoder    # one example
```

Every example becomes `build/<example>.elf`, `.hex` and `.bin`. A new example is only a new
folder with a `main.c`: CMake finds it (the folder name is the target name, unique across
modules). FAST level: `-DESPL_G0_CHECK_LEVEL=2`. Another SKU: `-DESPL_G0_DEVICE=...` and
`-DEX_LINKER_SCRIPT=...`.

## Building (Keil MDK)

Open `<MODULE>/<example>/<example>.uvprojx`, or the workspace `Peripherals.uvmpw` and use
Project > Batch Build. Arm Compiler 6, device STM32G0B1RETx, debugger ST-LINK.

## Status

Verified (2026-12-06): every image builds without a warning (`-Wall -Wextra -Wconversion
-Werror`) on STM32G0B1xx levels 0 and 2, STM32G0C1xx, STM32G071xx and STM32G030xx and all 53 Keil projects build with Keil MDK 5.41 /
Arm Compiler 6 with 0 errors and 0 warnings.
Reviewed line by line on 2026-12-06 against RM0444, ES0548, DS13560 and UM2324. **Not run on a board yet.** Pin names on the NUCLEO headers and several register constants
without a driver name (DMAMUX request ids, ADC / DAC trigger selections, alternate function
numbers) come from the datasheet and must be confirmed on the board; each README says where.
