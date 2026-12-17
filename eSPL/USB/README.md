# eSPL USB

USB device layer on top of TinyUSB: code shared by all MCU families and a thin port for each family.

| Path | Content |
|---|---|
| `common/usb_vendor_winusb` | Descriptors for one vendor interface (bulk IN + OUT) with WinUSB, no driver installation on Windows |
| `common/usb_zc_stream` | Zero-copy bulk stream class: application buffers go directly to the endpoint |
| `port/stm32g4` | STM32G4 USB full speed |
| `port/stm32h7` | STM32H7 OTG, full speed device |
| `port/m460` | Nuvoton M463 / M467 high speed device, with its own TinyUSB device driver `dcd_m460_hsusbd.c` |
| `Examples` | Keil MDK projects, see below |

TinyUSB is in `resources/ThirdParty/tinyusb/0.21.0-espl`: version 0.21.0 with eSPL fixes, device drivers for
`st/stm32_fsdev` and `synopsys/dwc2` only.

## Examples

| Project | Board | Function |
|---|---|---|
| `G431_TinyUsbVendor` | NUCLEO-G431RB, USB wired to PA11 (D-) and PA12 (D+) | Vendor class with WinUSB, bulk loopback |
| `H753_TinyUsbVendor` | NUCLEO-H753ZI, connector CN13 | Vendor class with WinUSB, bulk loopback |
| `H753_TinyUsbComposite` | NUCLEO-H753ZI, connector CN13 | CDC serial port with a small shell, 64 KB RAM disk, HID keyboard |

**NUCLEO-H753ZI:** CN13 cannot power the board. Power it from the ST-LINK connector CN1 first, then plug in CN13.

**VID / PID are test values** (0xCAFE, not registered). Replace them in `usb_app_config.h` before making a product.

The composite example accepts the shell command `keys <text>`, which types on the host without any access check. It is a
demonstration; remove it in a product.

## Using a port

1. Compile `port/<family>/usb_port.c` (for the M460 also `dcd_m460_hsusbd.c`), the files you need from `common`, and the
   TinyUSB sources `tusb.c`, `common/tusb_fifo.c`, `device/usbd.c`, the class files and the device driver.
2. Write `tusb_config.h` (it includes `usb_port_config.h` of the family) and, for `usb_vendor_winusb`, `usb_app_config.h`.
   The examples show both.
3. Set the system clock, call `usb_port_init()` and then `tusb_init()`. Call `tud_task()` and `usb_port_poll()` in the
   main loop.

`usb_port_init()` returns the number of the failed step (`USB_PORT_ERR_*`) and does not try to recover. Remote wake-up is
off in the G4 port because of a silicon erratum.

## Status

Pre-release. The H7 examples and the M460 port were run on NUCLEO-H753ZI and NuMaker-M467HJ. The G4 example is
build-tested only.

## License

MIT (repository `LICENSE`). TinyUSB is MIT (`resources/ThirdParty/tinyusb/0.21.0-espl/LICENSE`).
