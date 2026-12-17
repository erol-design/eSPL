/* Product-specific USB values of this example (read by common/usb_vendor_winusb.c).
 *
 * VID/PID ARE TEMPORARY (0xCAFE test VID, not registered): replace with the Autometry
 * VID/PID before product release. MCAN's VID/PID is deliberately not used; otherwise
 * MCAN.dll would take this prototype for an MCAN adapter and try to open it.
 * The interface GUID was generated for this prototype; it does not clash with MCAN's GUID. */
#ifndef USB_APP_CONFIG_H
#define USB_APP_CONFIG_H

#define USB_APP_VID            0xCAFEu
#define USB_APP_PID            0x4A47u
#define USB_APP_BCD_DEVICE     0x0001u
#define USB_APP_MAX_POWER_MA   100

#define USB_APP_MANUFACTURER   "Autometry"
#define USB_APP_PRODUCT        "G431 TinyUSB Vendor Prototype"
#define USB_APP_INTERFACE_NAME "Autometry Vendor"
#define USB_APP_INTERFACE_GUID "{7D3F2A61-5B0C-4E8A-9C21-4A47B0D1E3F5}"

#define USB_APP_EP_OUT         0x01u
#define USB_APP_EP_IN          0x81u
#define USB_APP_EP_SIZE        64

#endif /* USB_APP_CONFIG_H */
