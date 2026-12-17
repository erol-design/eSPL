/* USB port interface - each family provides the same header name in its own folder (port/<family>/usb_port.h).
 * common/ and the application know only this interface.
 *
 * STM32H7 port: USB2 OTG (OTG_HS2, alias OTG_FS) full-speed device, TinyUSB `dwc2` driver, embedded FS PHY,
 * 48 MHz HSI48 + CRS (USB2 SOF sync, crystal-less), DM PA11 / DP PA12 (AF10), VBUS PA9 (analog), VDD33USB
 * external (NUCLEO-H753ZI SB13 ON: USB33DEN = 1, USBREGEN = 0). Contract: eSPL/H7/Docs/v0.11_USB_CRS_CONTRACT.md.
 * SYSCLK / HCLK setup is not the port's job: the application (board) does it (OTG needs AHB of at least 30 MHz). The port only sets up
 * the USB supply, clock domain, pins and interrupt. PD10 (USB_PWR_EN, VBUS power switch) is not touched in device mode
 * (HW-914). */
#ifndef USB_PORT_H
#define USB_PORT_H

#include <stdint.h>

/* Failure step numbers (0 = success). The application writes them to its own fault record; the port does not try recovery, the step
 * is left unfinished. 30..38 have the same meaning as in the G4 port, 39.. are H7 specific. */
#define USB_PORT_OK               0u
#define USB_PORT_ERR_GPIO_CLOCK   30u
#define USB_PORT_ERR_GPIO_PINS    31u
#define USB_PORT_ERR_HSI48_START  32u
#define USB_PORT_ERR_HSI48_READY  33u
#define USB_PORT_ERR_CLK48_SELECT 34u /* RCC_SetUsbKernelSource(HSI48) */
#define USB_PORT_ERR_CRS_CLOCK    35u
#define USB_PORT_ERR_CRS_CONFIG   36u /* CRS_Config (or CRS_CalcReload / CRS_CalcErrorLimit) */
#define USB_PORT_ERR_CRS_ENABLE   37u
#define USB_PORT_ERR_USB_CLOCK    38u /* RCC_EnablePeriphClock(USB2OTGFS) */
#define USB_PORT_ERR_USB_SUPPLY   39u /* PWR_SetUsbSupply(EXTERNAL): PWR_ConfigSupply must be called first (SCUEN) */
#define USB_PORT_ERR_USB33_READY  40u /* USB33RDY did not rise within the bounded wait */

/* Sets up the USB supply (VDD33USB detector), HSI48, USBSEL, CRS, OTG bus clock and pins. Called once, before
 * tusb_init(). Precondition: PWR_ConfigSupply called (supply locked), system clock set. */
uint32_t usb_port_init(void);

/* Called from the main loop: counts and clears the CRS error flags (no recovery). */
void usb_port_poll(void);

/* Number of CRS errors seen by usb_port_poll (ERRF / SYNCERR / SYNCMISS / TRIMOVF). */
uint32_t usb_port_crs_error_count(void);

/* Number of USB supply losses seen by usb_port_poll: USB33RDY was 1, then became 0 (VDD33USB removed or dropped; monitored at
 * run time, usb_port_init only waits at startup). The port does not try recovery; the application decides (example: counts and prints). */
uint32_t usb_port_supply_fault_count(void);

/* Expired TinyUSB dwc2 register waits (eSPL patch 0001 of TinyUSB 0.21.0: bounded waits) and the site of the last one
 * (DWC2_WAIT_SITE_* of dwc2_common.h, 0 = none). A wait that expires at init makes tusb_init() return false; one that expires
 * while running (endpoint disable, FIFO flush) leaves that endpoint in an unknown state: the application decides the recovery
 * (tud_disconnect / tud_connect or a reset). */
uint32_t usb_port_dwc2_timeout_count(void);

/* TinyUSB events dropped because the event queue (CFG_TUD_TASK_QUEUE_SZ) was full (eSPL patch 0002; CCL-2 KSM-17). Expected 0;
 * a non-zero value means a lost transfer or bus event: the application decides the recovery (reconnect or reset). */
uint32_t usb_port_event_drop_count(void);

/* OUT bytes dropped because an endpoint stream FIFO was full (TinyUSB patch 0005, CCL-2 KSM-17) and IN endpoint timeout conditions
 * (patch 0011, CCL-2 KSM-13: the host did not acknowledge an IN packet in time and repeats it). Expected 0 / small. */
uint32_t usb_port_rx_drop_bytes(void);
uint32_t usb_port_in_timeout_count(void);
uint32_t usb_port_dwc2_last_timeout_site(void);

/* 96 bit unique ID for the serial number. */
void usb_port_get_uid(uint32_t uid[3]);

#endif /* USB_PORT_H */
