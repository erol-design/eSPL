# eSPL LAN

Ethernet layer for lwIP (`NO_SYS = 1`, raw API) on top of the eSPL Ethernet MAC drivers, and a Modbus library.

| Path | Content |
|---|---|
| `common` | `lan_netif`: lwIP network interface, independent of the MCU family; `lan_rand`: random numbers and TCP initial sequence numbers; `lan_prof.h`: optional cycle measurement hooks |
| `port/lwip` | lwIP configuration: `lwipopts.h`, `lwippools.h`, `arch/cc.h`, `lan_hooks.h` |
| `port/stm32h7` | Port for `eSPL/H7` (`stm32h7_eth`) |
| `port/stm32f4` | Port for STM32F407 / F417 with the [Autometry Ethernet driver](../../resources/SPL/STM32F4_SPL/STM32F4xx_ETH_Autometry/README.md); needs the ST Standard Peripheral Library V1.8.1, which is not in this repository |
| `port/m460` | Port for `eSPL/M467` (`m460_eth`) |
| `modbus` | Modbus TCP server and RTU slave, see its [README](modbus/README.md) |
| `Modbus-SM` | The same library plus RTU master and TCP client, see its [README](Modbus-SM/README.md) |
| `Examples/H753_QuickStart` | One-file lwIP example for NUCLEO-H753ZI: ping, UDP echo, TCP echo |
| `Examples/F407_QuickStart` | The same example for STM32F407 with a DP83848 PHY, see its [README](Examples/F407_QuickStart/README.md) |

lwIP is in `resources/ThirdParty/lwip/2.2.1-espl`: version 2.2.1 with eSPL fixes. Use this copy; the configuration
uses options that the original does not have.

## Adding it to a project

1. Sources: `common/lan_netif.c`, `common/lan_rand.c`, `port/<family>/lan_port.c`, the Ethernet and RNG drivers of the
   family, and from `lwip/2.2.1-espl/src` the files `core/*.c`, `core/ipv4/*.c` and `netif/ethernet.c`.
2. Include paths: `common`, `port/lwip`, `port/<family>` and `lwip/2.2.1-espl/src/include`.
3. TCP is off by default; define `LAN_LWIP_TCP=1` for the whole build to enable it.
4. The application provides `sys_now()`, the PHY handling (reset, auto-negotiation, link), MAC start / stop and the
   memory of the descriptor rings and buffers.
5. Call `lan_port_attach`, then `netif_add(..., mac, lan_netif_init, ethernet_input)`. In the main loop call
   `lan_rx_service`, `lan_tx_reclaim` and `sys_check_timeouts`.

Before TCP, DHCP or DNS is used, `lan_rand_init()` must have returned 0. On the M460 the application must provide the
entropy source `lan_m460_entropy`; the default one reports a failure.

## Rules

- `common` never includes a family header; everything specific to a family comes through `lan_port.h`.
- A received frame belongs to the application until `lan_port_rx_release`.
- `lan_low_output` reclaims finished transmit buffers only when few descriptors are free, so call `lan_tx_reclaim` in
  every turn of the main loop.

## Status

Pre-release. The H7, STM32F4 and M460 ports were run on NUCLEO-H753ZI, an STM32F407 board and NuMaker-M467HJ. The two
`QuickStart` examples are build-tested only.

## License

MIT (repository `LICENSE`). lwIP is BSD-3-Clause (`resources/ThirdParty/lwip/2.2.1-espl/COPYING`).
