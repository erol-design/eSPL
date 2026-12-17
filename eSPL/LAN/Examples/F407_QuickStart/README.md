# F407_QuickStart

lwIP on an STM32F407 / F417 with a TI DP83848 PHY (RMII): ping, UDP echo on port 7000, TCP echo on port 7001. After the
first UDP packet the board also sends `tick` once a second to that sender. Address 192.168.50.2 / 24, set in `main.c`.

**Build tested only; this example has not run on a board yet.** The Ethernet driver, the LAN port and the same start-up
order were run on an STM32F407 board.

There is no project file, because the ST library is not part of this repository. Create a project for your device and add
the files below.

## Files

| From | Files |
|---|---|
| This folder | `main.c`, `stm32f4xx_conf.h` |
| `resources/SPL/STM32F4_SPL/STM32F4xx_ETH_Autometry` | `Src/stm32f4xx_eth.c`, `Phy/eth_phy_dp83848.c` |
| `eSPL/LAN` | `common/lan_netif.c`, `common/lan_rand.c`, `port/stm32f4/lan_port.c` |
| `resources/ThirdParty/lwip/2.2.1-espl/src` | `core/*.c`, `core/ipv4/*.c`, `netif/ethernet.c` |
| ST `STM32F4xx_DSP_StdPeriph_Lib` V1.8.1 (st.com) | `stm32f4xx_rcc.c`, `stm32f4xx_gpio.c`, `stm32f4xx_rng.c`, `system_stm32f4xx.c`, `startup_stm32f40_41xxx.s` |

## Settings

- Defines: `STM32F40_41xxx`, `USE_STDPERIPH_DRIVER`, `LAN_LWIP_TCP=1`
- Include paths, in this order:
  1. `eSPL/G4/CMSIS/Core/Include` (the CMSIS Core headers of the ST package do not compile with Arm Compiler 6)
  2. this folder
  3. `Inc` and `Phy` of the Ethernet driver, `eSPL/Common/Inc`
  4. `eSPL/LAN/common`, `eSPL/LAN/port/lwip`, `eSPL/LAN/port/stm32f4`
  5. `resources/ThirdParty/lwip/2.2.1-espl/src/include`
  6. ST: `CMSIS/Device/ST/STM32F4xx/Include`, `STM32F4xx_StdPeriph_Driver/inc`
- Startup file: raise `Stack_Size` from 0x400 to 0x1000.
- Data in SRAM1 (0x20000000). Do not place it in the CCM RAM at 0x10000000: the Ethernet DMA cannot reach it.

Size with Arm Compiler 6.22 `-Oz`: about 40 KB flash, 72 KB RAM.

## Board

| Signal | Pin | Signal | Pin |
|---|---|---|---|
| REF_CLK (50 MHz input) | PA1 | TX_EN | PB11 |
| MDIO | PA2 | TXD0 | PB12 |
| CRS_DV | PA7 | TXD1 | PB13 |
| MDC | PC1 | RXD0 / RXD1 | PC4 / PC5 |

Check these points for your board:

- **TX pins:** many boards use PG11, PG13 and PG14 instead of PB11, PB12 and PB13. Change `Pins()`.
- **Crystal:** the ST `SystemInit` expects 25 MHz. For 8 MHz set `HSE_VALUE` to 8000000 **and** `PLL_M` to 8 in
  `system_stm32f4xx.c`; one without the other gives a wrong clock.
- **PHY:** for another type replace the `Phy_*` functions.
- **MAC address:** `g_mac` must be unique in the network.

## Test

Set the PC to 192.168.50.1 / 24, connect the cable and run `ping 192.168.50.2`.

If there is no answer, read `g_boot_error` in the debugger:

| Value | Meaning |
|---|---|
| 0 | Started; check cable, PC address and TX pins |
| 1 | The system clock is not the PLL: crystal not started |
| 2 | LAN port not attached |
| 3 | MAC initialisation failed, usually no 50 MHz clock on PA1 |
| 4 | No PHY found, or not a DP83848 |
| 5 | PHY reset or auto-negotiation start failed |
| 6 | No random number, usually the 48 MHz PLL output is wrong |
| 7 | lwIP interface not created |
| 10, 20, 30 | UDP or TCP set-up failed |

The example does not recover from a fatal DMA bus error; a product should check `ETH_GetDmaStatus` for `ETH_DMA_FBE`.
