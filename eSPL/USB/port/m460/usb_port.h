/* USB port interface - each family provides the same header name in its own folder
 * (port/<family>/usb_port.h). common/ and the application know only this interface.
 *
 * Nuvoton M460 port (M463 / M467): HSUSBD high-speed device controller (0x4001_9000, IRQ USBD20_IRQn) with the eSPL
 * TinyUSB driver dcd_m460_hsusbd.c (this folder; contract DCD_CONTRACT_M460.md). Dedicated pins HSUSB_D+ / HSUSB_D- /
 * HSUSB_VBUS (no multi-function pin setup). The HSUSB PHY runs from the external crystal (HXT): the application enables
 * HXT and sets HCLK; the port only checks that HXT is stable, sets the PHY role and enables the HSUSBD clock.
 * There is no CRS on the M460; usb_port_poll and usb_port_crs_error_count keep the common interface. */
#ifndef USB_PORT_H
#define USB_PORT_H

#include <stdint.h>

/* Failure step numbers (0 = success). The application writes them to its own fault record;
 * the port does not try recovery, the step is left unfinished. */
#define USB_PORT_OK 0u
#define USB_PORT_ERR_HXT_READY 40u    /* HXT not stable (CLK_STATUS.HXTSTB = 0) */
#define USB_PORT_ERR_UNLOCK 41u       /* SYS_UnlockReg failed: SYS_USBPHY / SYS_IPRST0 are write protected */
#define USB_PORT_ERR_PHY_ROLE 42u     /* SYS_USBPHY read back without HSUSBEN / HSUSBACT or with a role other than device */
#define USB_PORT_ERR_USB_CLOCK 43u    /* CLK_AHBCLK0.HSUSBDCKEN read back 0 */

/* Checks HXT, selects the HSUSB PHY device role (SYS_USBPHY), enables the HSUSBD clock and resets the controller.
 * Called once, before tusb_init(). The register lock state is restored before return. */
uint32_t usb_port_init(void);

/* HSUSBD controller reset for a software disconnect (DCD_CONTRACT_M460.md U-08), called by dcd_disconnect: a
 * high-speed host does not see the D+ pull-up alone (board 2026-12-07); after the controller reset it does, and the
 * driver initializes the controller again in dcd_connect. The transceiver (SYS_USBPHY) stays on: with HSUSBEN 0 any
 * HSUSBD register access stalls the bus for good (board 2026-12-07, only a hardware reset recovers).
 * Returns USB_PORT_OK or USB_PORT_ERR_UNLOCK. The register lock state is restored before return. */
uint32_t usb_port_controller_reset(void);

/* Nothing to poll on the M460 (no CRS); kept for the common interface. */
void usb_port_poll(void);

/* Always 0 on the M460 (no CRS). */
uint32_t usb_port_crs_error_count(void);

/* 96 bit unique ID (FMC READ_UID, TRM 6.5) for the serial number; a word that could not be read is 0xFFFFFFFF. */
void usb_port_get_uid(uint32_t uid[3]);

#endif /* USB_PORT_H */
