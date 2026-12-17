/* Family-dependent TinyUSB settings - included by the application's tusb_config.h.
 * Nuvoton M460 HSUSBD: rhport 0 = HSUSBD, high-speed device; driver dcd_m460_hsusbd.c (this folder). */
#ifndef USB_PORT_CONFIG_H
#define USB_PORT_CONFIG_H

/* The NUC505 USBD20 is the same controller as the M460 HSUSBD; in TinyUSB 0.21 this MCU value only selects
 * TUP_DCD_ENDPOINT_MAX 12 and TUP_RHPORT_HIGHSPEED 1 (tusb_mcu.h). The fork has no NUC505 driver, so the eSPL driver is
 * the only DCD in the build. */
#define CFG_TUSB_MCU OPT_MCU_NUC505
#define USB_PORT_M460_HSUSBD 1

#ifndef CFG_TUD_MAX_SPEED
#define CFG_TUD_MAX_SPEED OPT_MODE_HIGH_SPEED
#endif
#define CFG_TUSB_RHPORT0_MODE (OPT_MODE_DEVICE | CFG_TUD_MAX_SPEED)

/* The driver supports a 64-byte control endpoint only (CEP buffer 64 bytes). */
#define CFG_TUD_ENDPOINT0_SIZE 64

/* Isochronous endpoints are not supported by the driver (dcd_edpt_iso_alloc returns false). */

/* Remote wakeup off in this release: OPER.RESUMEEN is written by dcd_remote_wakeup but the resume timing is not checked
 * on the board (P5). The common/ descriptor stops the build with USB_APP_REMOTE_WAKEUP=1. */
#define USB_PORT_REMOTE_WAKEUP_SUPPORTED 0

/* No M460 errata published (FAE question S-2 open); nothing to list here. */

#endif /* USB_PORT_CONFIG_H */
