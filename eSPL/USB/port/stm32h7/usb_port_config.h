/* Family-dependent TinyUSB settings - included by the application's tusb_config.h.
 * STM32H743 / H753: rhport 0 = USB2 OTG (CMSIS USB_OTG_FS_PERIPH_BASE, OTG_FS_IRQn), full-speed device. */
#ifndef USB_PORT_CONFIG_H
#define USB_PORT_CONFIG_H

#define CFG_TUSB_MCU          OPT_MCU_STM32H7
#define CFG_TUSB_RHPORT0_MODE (OPT_MODE_DEVICE | OPT_MODE_FULL_SPEED)
#define CFG_TUD_MAX_SPEED     OPT_MODE_FULL_SPEED

/* DMA off (TinyUSB dwc2 default: slave / FIFO mode): ES0392 2.25.4 (isochronous IN, buffer DMA) does not apply, no DTCM / cache
 * coherency issue (eSPL/H7/Docs/v0.11_USB_CRS_CONTRACT.md). */
#define CFG_TUD_DWC2_DMA_ENABLE 0

/* VBUS sensing: the board connects VBUS to PA9 (SB23): a self-powered device sees the connection through VBUS (HW-910). */
#define CFG_TUD_VBUS_DETECT_HW 1

/* Remote wakeup off in this release (USB suspend and Stop / Standby out of scope: contract D-8). */
#define USB_PORT_REMOTE_WAKEUP_SUPPORTED 0

/* ES0392: 2.2.13 (no load above 5 mA on DP / DM) only rev Y / W; even so no external load is connected to DP / DM. 2.25.5 / 2.25.6 /
 * 2.25.7 are in the TinyUSB dwc2 layer (HW-912, the source is read when the port is completed). */

#endif /* USB_PORT_CONFIG_H */
