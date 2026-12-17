# Peripheral examples - several scenarios per driver

The ST Standard Peripheral Library layout for eSPL G4: one folder per module, one folder per
example, each example a `main.c` and a `README.md` (description, hardware, expected console
output, driver calls). Sixty-two examples cover every driver module of `Inc/` (33 modules).
The series follows the G0 one (`../../../G0/Examples/Peripherals`); G4-only modules (CORDIC,
FMAC, HRTIM, OPAMP, QSPI, FMC, SAI) have their own scenarios.

```
Peripherals/
  Common/ex_board.c, ex_board.h               board helpers shared by every example
  <MODULE>/<MODULE>_<Scenario>/main.c         example code
  <MODULE>/<MODULE>_<Scenario>/README.md      what it does, wiring, expected result
  <MODULE>/<MODULE>_<Scenario>/<name>.uvprojx Keil project
  Peripherals.uvmpw                           Keil workspace with every project
  CMakeLists.txt                              CMake: every example folder is one image
```

All examples use the board helpers of `Common/ex_board.c` (1 ms tick, LED, button, console,
optional 170 MHz clock) and three habits: caller duties first, no driver waits (`EX_WAIT` with a
time bound), every status checked (`EX_CHECK`, errors stop visibly in `Ex_Fatal`, the status and
line stay in `g_ex_fatal_status` / `g_ex_fatal_line`).

## Board

NUCLEO-G431RB (STM32G431RBTx, MB1367): LED LD2 PA5, button B1 PC13 (pressed = high), console
LPUART1 PA2 / PA3 AF12 on the ST-LINK virtual COM port (115200 8N1, kernel clock HSI16, so the
baud rate does not change with the system clock), HSE 24 MHz crystal X3, LSE 32.768 kHz crystal
X2. The examples start on HSI16 (16 MHz); those that need speed or an exact clock call
`Ex_SystemClock170MHz()` (HSE -> PLL 170 MHz, Range 1 boost). Wiring is one jumper or none for
most examples; each README names the pins.

VREF+ is always driven by the board on MB1367 (JP8): `VREFBUF_Reference` keeps the internal
reference off unless it is built with `-DEX_VREFBUF_JP8_REMOVED=1` after JP8 is removed.

Every example builds on every G4 SKU. An example whose peripheral the selected SKU lacks (HRTIM,
QUADSPI, FMC, SAI, I2C3, ...) builds a short stub that prints "needs a SKU with ..." and stops.
HRTIM and QSPI need a NUCLEO-G474RE (same pins and helpers; CMake `-DESPL_G4_DEVICE=STM32G474xx`,
Keil: change the device and the startup file); `FMC_ExternalSram` needs a G473/G474/G483/G484 in
LQFP100/128 with an SRAM on the FMC bus.

## Build

**Keil MDK 5.41 (Arm Compiler 6):** open `Peripherals.uvmpw` (Project > Batch Build) or one
`<example>.uvprojx`.

**Arm GCC + CMake:**

```sh
cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../cmake/arm-none-eabi-gcc.cmake
cmake --build build                       # every example
cmake --build build --target ADC_DmaScan  # one example
```

**None of the examples has run on a board yet.** They are build-verified only.

## Index

| Module | Example | What it shows | Wiring |
|---|---|---|---|
| ADC | `ADC_DmaScan` | PA0, PA1, temperature sensor, VREFINT scanned; circular DMA; VREF+ | voltages on PA0, PA1 |
| ADC | `ADC_Temperature` | Die temperature with TS_CAL1 / TS_CAL2, VREF+ correction, 16x oversampling | - |
| ADC | `ADC_TimerTrigger` | TIM3 TRGO 1 kHz sampling, DMA half / complete buffers | signal on PA0 |
| ADC | `ADC_AnalogWatchdog` | AWD1 window 1.0..2.0 V on PA0, filter, flag polled | pot on PA0 |
| ADC | `ADC_Differential` | Differential PA0 - PA1, single-ended and differential calibration | PA0, PA1 |
| COMP | `COMP_Threshold` | COMP1 PA1 vs DAC3 threshold, hysteresis, output pin, EXTI interrupt | pot on PA1 |
| CORDIC | `CORDIC_SinCos` | q1.31 and q1.15 cosine / sine vs `cosf` / `sinf`, error and cycles | - |
| CORDIC | `CORDIC_PhaseMagnitude` | atan2 and magnitude in one operation, precision vs modulus | - |
| CRC | `CRC_Polynomials` | CRC-8, CRC-16, CRC-32 catalogue values, reflection, mixed feed widths | - |
| CRS | `CRS_Hsi48Trim` | HSI48 measured and auto-trimmed against LSE | - |
| DAC | `DAC_DmaSine` | 1 kHz sine table by circular DMA, TIM6 trigger | scope on PA4 |
| DAC | `DAC_WaveGeneration` | Triangle, noise and the G4 sawtooth generator | scope on PA4 |
| DBGMCU | `DBGMCU_DeviceId` | DEV_ID / REV_ID, flash size, UID; IWDG and TIM6 frozen in debug halt | - |
| DMA | `DMA_MemToMem` | SRAM -> SRAM, flash -> SRAM with width change, transfer error | - |
| DMA | `DMA_Circular` | Console RX by circular DMA, half / complete interrupts, overwrite report | - |
| DMAMUX | `DMAMUX_RequestGenerator` | LPTIM1 trigger -> request generator -> DMA -> TIM2 CCR1 (LD2 breathes) | - |
| EXTI | `EXTI_RisingFalling` | Both edges of B1, debounce, press duration | - |
| FDCAN | `FDCAN_Loopback` | Internal loop-back, 11 / 29-bit IDs, acceptance filters | - |
| FDCAN | `FDCAN_FdBrs` | CAN FD 64-byte frames, bit-rate switch 2 Mbit/s, TDC | - |
| FDCAN | `FDCAN_Normal` | Real bus 500 kbit/s, RX interrupt, error counters, manual bus-off recovery | transceiver PA11 / PA12 |
| FDCAN | `FDCAN_FastPath` | `stm32g4_fast.h` FDCAN accessors in the RX interrupt | - |
| FLASH | `FLASH_OptionBytes` | Option bytes decoded (read only), WRP / PCROP / SEC areas, ECC | - |
| FLASH | `FLASH_DataLog` | Append-only double-word log in the last page, erase when full | - |
| FMAC | `FMAC_FirFilter` | 15-tap q1.15 FIR vs a bit-exact software model, cycles | - |
| FMAC | `FMAC_IirFilter` | First-order IIR, gain, saturation and clipping | - |
| FMC | `FMC_ExternalSram` | NE1 asynchronous 16-bit SRAM timing, bus and address line test | G474 LQFP100/128 + SRAM |
| GPIO | `GPIO_ButtonLed` | First program: board helpers, GPIO_Init / Write / Read | - |
| GPIO | `GPIO_FastToggle` | `GPIO_Write` vs `GPIO_FastSet` / `GPIO_FastReset`, cycles at 16 and 170 MHz | scope on PA8 (optional) |
| HRTIM | `HRTIM_Pwm` | 100 kHz PWM from the 5.44 GHz high-resolution clock, duty steps | G474, scope on PA8 |
| HRTIM | `HRTIM_DeadTime` | Half bridge PA8 / PA9 with 100 ns dead time, RUN / IDLE | G474, scope on PA8, PA9 |
| I2C | `I2C_MasterSlave` | I2C1 controller to I2C3 target on one board, polled | PA15-PC8, PB7-PC9 |
| I2C | `I2C_Eeprom24C` | 24Cxx page write, bounded ACK polling, read-back compare | 24Cxx on PA8 / PA9 |
| IWDG | `IWDG_Window` | Window mode; an early refresh resets; reset cause printed | - |
| LPTIM | `LPTIM_PwmLse` | 1024 Hz PWM from LSE, duty steps | scope on PB2 |
| LPTIM | `LPTIM_StopWakeup` | Stop 1 wake-up by LPTIM1 on LSI | - |
| NVIC | `NVIC_Priorities` | Preemption, subpriority, grouping, BASEPRI checked by a trace | - |
| OPAMP | `OPAMP_Pga` | Offset calibration, follower and PGA gains, DAC3 -> OPAMP3 -> ADC2 inside | - |
| PWR | `PWR_StopWakeup` | Stop 1, wake by RTC wake-up timer or B1, wake source printed | - |
| PWR | `PWR_Pvd` | PVD_IN on PB7, interrupt on both edges | pot on PB7 |
| QSPI | `QSPI_FlashJedecId` | NOR flash JEDEC ID, fast read, memory-mapped window (read only) | G474 + NOR flash |
| RCC | `RCC_ClockSwitch` | HSI16 <-> PLL 170 MHz, flash latency order, SysTick re-init | - |
| RCC | `RCC_Mco` | MCO on PA8: seven sources with dividers | counter on PA8 |
| RNG | `RNG_Random` | HSI48 clock, 20 000 bits, monobit test, seed / clock errors visible | - |
| RTC | `RTC_Alarm` | Alarm B every second, alarm A every 10 s, interrupts | - |
| RTC | `RTC_WakeupTimer` | 1 s wake-up from Stop 1 | - |
| RTC | `RTC_TimestampTamper` | Tamper on PA0 erases backup registers, timestamp of the event | PA0 to GND |
| SAI | `SAI_I2sLoopback` | Block A I2S master TX to block B internal-sync slave RX | PC1 to PB5 |
| SPI | `SPI_DmaLoopback` | SPI2 16-bit frames by DMA both ways, start / stop order | PB15 to PB14 |
| SPI | `SPI_FlashJedecId` | SPI NOR flash: wake, JEDEC ID, status, read (read only) | NOR flash on SPI1 |
| SYSCFG | `SYSCFG_CcmSram` | CCM SRAM and its alias, DMA access, write protection, erase | - |
| TIM | `TIM_BasicIrq` | TIM6 update interrupt, driver flag clear (no re-entry) | - |
| TIM | `TIM_ComplementaryPwm` | TIM1 CH1 / CH1N, dead time, break input, MOE | scope PA8 / PA7, PA6 break |
| TIM | `TIM_Encoder` | x4 quadrature encoder with simulated input | PA0-PA6, PA1-PA7 |
| TIM | `TIM_InputCapture` | TIM3 measures frequency and duty of a TIM1 PWM | PA8 to PA6 and PA7 |
| TIM | `TIM_OnePulse` | B1-triggered single pulse with delay | - |
| TIM | `TIM_OutputCompareToggle` | Four toggle channels on one free-running counter | scope (optional) |
| USART | `USART_InterruptRing` | Interrupt-driven TX / RX rings with the hardware FIFOs | PC4 to PC5 |
| USART | `USART_DmaTxRx` | TX and RX by DMA, start / stop order | PC4 to PC5 |
| USART | `USART_Rs485` | Hardware driver enable (DE) timing | PC4 to PC5, PA12 |
| USART | `USART_AutoBaud` | Auto baud detection 1200..921600 bit/s | PB10 to PC5 |
| VREFBUF | `VREFBUF_Reference` | VREFBUF scales and trim, VREF+ measured; JP8 rule | - |
| WWDG | `WWDG_EarlyWakeup` | Window watchdog, early wakeup interrupt, reset cause | - |

## Driver gaps seen while writing the examples

Where a driver has no API the example uses CMSIS registers directly, with a comment:
DAC wave / sawtooth generator (WAVE, MAMP, STR, STMODR), DMAMUX request generator (RGxCR),
ADC interrupt enable (IER), TIM capture / compare interrupt enable and slave mode, FDCAN clock
divider, RTC TAMPTS bit, flash WRP / PCROP / SEC registers and ACR read-back, USART BRR read-back,
DWT cycle counter, BASEPRI. `Inc/stm32g4_dma.h` names no TC / HT / TE flag bits; the examples
define them locally.
