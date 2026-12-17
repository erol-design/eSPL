/* Family-independent USB descriptors: a single vendor interface (bulk OUT + bulk IN)
 * and WinUSB (BOS + MS OS 2.0). Windows 8.1+ binds the device without installing a driver.
 *
 * Product-specific values come from the application's "usb_app_config.h" file:
 *   USB_APP_VID, USB_APP_PID, USB_APP_BCD_DEVICE, USB_APP_MAX_POWER_MA
 *   USB_APP_MANUFACTURER, USB_APP_PRODUCT, USB_APP_INTERFACE_NAME (ASCII string)
 *   USB_APP_INTERFACE_GUID ("{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}", 38 characters)
 *   USB_APP_EP_OUT, USB_APP_EP_IN (e.g. 0x01, 0x81), USB_APP_EP_SIZE (FS bulk: 64)
 *   USB_APP_REMOTE_WAKEUP (optional, default 0; the port must allow it with USB_PORT_REMOTE_WAKEUP_SUPPORTED
 *   - not allowed on G4, ERRATA ES0431 2.16.1 / ES0430 2.20.1 / ES0523 2.16.1)
 *
 * This module provides the tud_descriptor_*_cb functions. tud_vendor_control_xfer_cb
 * stays in the application: the application calls usb_winusb_control_xfer() first; if it returns false
 * it checks its own vendor requests (products like MCAN have their own requests). */
#ifndef USB_VENDOR_WINUSB_H
#define USB_VENDOR_WINUSB_H

#include <stdbool.h>
#include <stdint.h>
#include "tusb.h"

/* Vendor code declared in BOS: the host sends the GET_MS_OS_20 request with this bRequest.
 * The application's own vendor requests must not use this value. */
#define USB_WINUSB_VENDOR_CODE 0x20u

/* If the request is an MS OS 2.0 descriptor request, answers it and returns true; otherwise does not touch it and
 * returns false (the application checks its own requests or returns false for STALL). */
bool usb_winusb_control_xfer(uint8_t rhport, uint8_t stage, const tusb_control_request_t *request);

#endif /* USB_VENDOR_WINUSB_H */
