/* Product-specific USB values of the composite example (read by usb_descriptors.c).
 *
 * VID/PID ARE TEMPORARY (0xCAFE test VID, not registered): replace with the Autometry VID/PID before product release.
 * The PID differs from H753_TinyUsbVendor (0x4A49): Windows caches the driver binding and the descriptors per VID/PID
 * (and serial number), so one PID for two different interface sets would make the second device enumerate with the first
 * one's cached data. */
#ifndef USB_APP_CONFIG_H
#define USB_APP_CONFIG_H

#define USB_APP_VID            0xCAFEu
#define USB_APP_PID            0x4A4Au
#define USB_APP_BCD_DEVICE     0x0001u
#define USB_APP_SELF_POWERED   1   /* NUCLEO-H753ZI: the board is powered from the ST-LINK USB (CN13 cannot power the board) */
#define USB_APP_MAX_POWER_MA   0   /* self-powered: no current is drawn from the bus */

#define USB_APP_MANUFACTURER   "Autometry"
#define USB_APP_PRODUCT        "H753 TinyUSB Composite"
#define USB_APP_CDC_NAME       "eSPL CDC"
#define USB_APP_MSC_NAME       "eSPL RAM Disk"
#define USB_APP_HID_NAME       "eSPL Keyboard"

/* Endpoints (full speed). The dwc2 core of the H7 OTG FS has 9 endpoints per direction; the TX FIFOs are allocated by TinyUSB
 * when the endpoints open (EP0 IN 64 B, CDC notify 16 B, CDC data 64 B, MSC 64 B, HID 16 B: far below the 4 KB FIFO RAM). */
#define USB_APP_EP_CDC_NOTIF   0x81u
#define USB_APP_EP_CDC_OUT     0x02u
#define USB_APP_EP_CDC_IN      0x82u
#define USB_APP_EP_MSC_OUT     0x03u
#define USB_APP_EP_MSC_IN      0x83u
#define USB_APP_EP_HID_IN      0x84u
#define USB_APP_EP_SIZE        64   /* FS bulk packet size (CDC data, MSC) */
#define USB_APP_CDC_NOTIF_SIZE 8    /* CDC notification: 8 B header (SERIAL_STATE adds 2 B data, two packets) */
#define USB_APP_HID_EP_SIZE    8    /* boot keyboard report: modifier, reserved, 6 key codes */
#define USB_APP_HID_INTERVAL   10   /* ms */

#endif /* USB_APP_CONFIG_H */
