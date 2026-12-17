# Ethernet MAC driver for STM32F407 / F417

Written by Autometry, MIT license (repository `LICENSE`). It does not contain code of the ST `STM32F4x7_ETH_Driver`.
The API follows the eSPL H7 Ethernet driver. The LAN port `eSPL/LAN/port/stm32f4` uses it.

- RMII only, one transmit and one receive ring, one buffer per frame
- MDIO access, 10 / 100 Mbit/s, start / stop / abort, optional checksum offload, optional zero-copy receive
- Not included: MII, PTP, wake-up, VLAN, flow control, jumbo frames

`Phy/eth_phy_dp83848.c/.h` is an optional helper for the TI DP83848 PHY: address scan, reset, auto-negotiation restart,
link / speed / duplex. The application provides `Phy_GetMs()`, a running millisecond counter. For another PHY write the
same functions with `ETH_MdioRead` / `ETH_MdioWrite`.

Typical order: `ETH_Init`, `Phy_ScanBus`, `Phy_Reset`, `Phy_AnRestart`, then poll `Phy_Link`; when it returns 1 call
`ETH_SetLink` with the speed and duplex and `ETH_Start`. When the link is lost call `ETH_Stop`.
Complete example with lwIP: `eSPL/LAN/Examples/F407_QuickStart`.

## Needed from ST (not in this repository)

`STM32F4xx_DSP_StdPeriph_Lib` **V1.8.1** from st.com, under its own license terms:

- `stm32f4xx.h` (CMSIS Device), startup and system file; define `STM32F40_41xxx`
- `stm32f4xx_rng.c/.h`, used by the LAN port, and the GPIO / RCC drivers for the board setup

The CMSIS Core headers in that package do not compile with Arm Compiler 6 (`unknown register name 'vfpcc'`). Use CMSIS
Core 5 instead, for example `eSPL/G4/CMSIS/Core/Include`, and put it **before** the ST include paths.

Include paths of this repository: `Inc` of this folder and `eSPL/Common/Inc`.

The header `Inc/stm32f4xx_eth.h` describes pins, clock and reset order, memory rules and the call sequence. The rings and
buffers must be in SRAM1 / SRAM2; the Ethernet DMA cannot reach the CCM RAM. `Docs/ETH_CONTRACT.md`, cited in the
comments, is an internal design document and is not published.

## Status

Run on an STM32F407 board with a DP83848 PHY and lwIP. The published PHY helper differs from the version used on the board
only in its time source (`Phy_GetMs`); in this form it is tested on a PC only. Pre-release.
