/* Family-dependent TinyUSB settings - included by the application's tusb_config.h. */
#ifndef USB_PORT_CONFIG_H
#define USB_PORT_CONFIG_H

#define CFG_TUSB_MCU          OPT_MCU_STM32G4
#define CFG_TUSB_RHPORT0_MODE (OPT_MODE_DEVICE | OPT_MODE_FULL_SPEED)
#define CFG_TUD_MAX_SPEED     OPT_MODE_FULL_SPEED

/* ERRATA ES0431 2.16.1 / ES0430 2.20.1 / ES0523 2.16.1 (ESOF interrupt timing
 * desynchronized after resume signaling): when the device starts resume, the SUSP interrupt
 * must be masked for 3 ms (SUSPM). TinyUSB 0.21 dcd_remote_wakeup (dcd_stm32_fsdev.c) sets RESUME
 * without masking SUSPM; since the TinyUSB
 * source is not patched by hand, remote wakeup is not supported in this port. The common/
 * descriptor stops the build with USB_APP_REMOTE_WAKEUP=1. To enable it, first write the
 * workaround (SUSPM 3 ms) in this port.
 * ERRATA ES0431 2.16.2 / ES0430 2.20.2 / ES0523 2.16.2 (Incorrect CRC16 in the memory
 * buffer): the CRC16 bytes in the PMA may be wrong. TinyUSB reads only rx_count bytes,
 * not affected; the application must not read CRC bytes from the PMA either. */
#define USB_PORT_REMOTE_WAKEUP_SUPPORTED 0

#endif /* USB_PORT_CONFIG_H */
