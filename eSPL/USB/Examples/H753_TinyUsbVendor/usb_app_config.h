/* Product-specific USB values of this example (read by common/usb_vendor_winusb.c).
 *
 * VID/PID ARE TEMPORARY (0xCAFE test VID, not registered): replace with the Autometry
 * VID/PID before product release. MCAN's VID/PID is deliberately not used; otherwise
 * MCAN.dll would take this prototype for an MCAN adapter and try to open it.
 * The interface GUID was generated for this prototype; it does not clash with MCAN's GUID. */
#ifndef USB_APP_CONFIG_H
#define USB_APP_CONFIG_H

#define USB_APP_VID            0xCAFEu
#define USB_APP_PID            0x4A49u
#define USB_APP_BCD_DEVICE     0x0001u
#define USB_APP_SELF_POWERED   1   /* NUCLEO-H753ZI: the board is powered from the ST-LINK USB (CN13 cannot power the board) */
#define USB_APP_MAX_POWER_MA   0   /* self-powered: no current is drawn from the bus */

#define USB_APP_MANUFACTURER   "Autometry"
#define USB_APP_PRODUCT        "H753 TinyUSB Vendor Prototype"
#define USB_APP_INTERFACE_NAME "Autometry Vendor"
#define USB_APP_INTERFACE_GUID "{3B9E54D8-61A2-4F7C-8E13-7A53C0D9B2E4}"

#define USB_APP_EP_OUT         0x01u
#define USB_APP_EP_IN          0x81u
#define USB_APP_EP_SIZE        64

#endif /* USB_APP_CONFIG_H */
