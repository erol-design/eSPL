/* USB descriptors of the composite example: CDC ACM (IAD, 2 interfaces) + MSC + HID keyboard. Values: usb_app_config.h.
 * Windows binds the in-box drivers: usbser.sys (CDC ACM, Windows 10+), USBSTOR (MSC), kbdhid.sys (HID boot keyboard). */
#include <string.h>
#include "tusb.h"
#include "usb_app_config.h"
#include "usb_port.h"

enum
{
    ITF_NUM_CDC = 0,
    ITF_NUM_CDC_DATA,
    ITF_NUM_MSC,
    ITF_NUM_HID,
    ITF_NUM_TOTAL
};

enum
{
    STRID_LANGID = 0,
    STRID_MANUFACTURER,
    STRID_PRODUCT,
    STRID_SERIAL,
    STRID_CDC,
    STRID_MSC,
    STRID_HID,
    STRID_COUNT
};

/* ---- Device: IAD composite (class 0xEF / 0x02 / 0x01), required because CDC ACM uses two interfaces ---- */
static const tusb_desc_device_t desc_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USB_APP_VID,
    .idProduct = USB_APP_PID,
    .bcdDevice = USB_APP_BCD_DEVICE,
    .iManufacturer = STRID_MANUFACTURER,
    .iProduct = STRID_PRODUCT,
    .iSerialNumber = STRID_SERIAL,
    .bNumConfigurations = 0x01,
};

const uint8_t *tud_descriptor_device_cb(void)
{
    return (const uint8_t *)&desc_device;
}

/* ---- HID report: boot keyboard (no report ID; 8 B input report, 1 B LED output report) ---- */
static const uint8_t desc_hid_report[] = {
    TUD_HID_REPORT_DESC_KEYBOARD()
};

const uint8_t *tud_hid_descriptor_report_cb(uint8_t instance)
{
    return (instance == 0U) ? desc_hid_report : NULL; /* single HID interface (CFG_TUD_HID 1) */
}

/* ---- Configuration ---- */
#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_MSC_DESC_LEN + TUD_HID_DESC_LEN)
#define CONFIG_ATTRIBUTES ((USB_APP_SELF_POWERED != 0) ? TUSB_DESC_CONFIG_ATT_SELF_POWERED : 0x00) /* no remote wakeup */

static const uint8_t desc_configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, CONFIG_ATTRIBUTES, USB_APP_MAX_POWER_MA),
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, STRID_CDC, USB_APP_EP_CDC_NOTIF, USB_APP_CDC_NOTIF_SIZE, USB_APP_EP_CDC_OUT, USB_APP_EP_CDC_IN,
                       USB_APP_EP_SIZE),
    TUD_MSC_DESCRIPTOR(ITF_NUM_MSC, STRID_MSC, USB_APP_EP_MSC_OUT, USB_APP_EP_MSC_IN, USB_APP_EP_SIZE),
    TUD_HID_DESCRIPTOR(ITF_NUM_HID, STRID_HID, HID_ITF_PROTOCOL_KEYBOARD, sizeof(desc_hid_report), USB_APP_EP_HID_IN,
                       USB_APP_HID_EP_SIZE, USB_APP_HID_INTERVAL),
};
/* wTotalLength is written by hand from the descriptor lengths: checked against the array (CCL-2 YAP-03) */
TU_VERIFY_STATIC(sizeof(desc_configuration) == CONFIG_TOTAL_LEN, "CONFIG_TOTAL_LEN != configuration descriptor size");
TU_VERIFY_STATIC(USB_APP_HID_EP_SIZE == CFG_TUD_HID_EP_BUFSIZE, "HID endpoint size and TinyUSB buffer differ");

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    /* single configuration (bNumConfigurations = 1): any other index STALLs (CCL-2 PRT-17) */
    return (index == 0U) ? desc_configuration : NULL;
}

/* ---- Strings ---- */
static const char *const string_desc_arr[STRID_COUNT] = {
    NULL, /* LANGID separately */
    USB_APP_MANUFACTURER,
    USB_APP_PRODUCT,
    NULL, /* serial number: 96 bit UID from the port */
    USB_APP_CDC_NAME,
    USB_APP_MSC_NAME,
    USB_APP_HID_NAME,
};

static uint16_t desc_str[1U + 32U];

/* 96 bit UID -> 24 hexadecimal characters (same form as common/usb_vendor_winusb.c). */
static uint32_t serial_from_uid(uint16_t *out, uint32_t max_chars)
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t uid[3];
    uint32_t n = 0U;

    usb_port_get_uid(uid);
    for (uint32_t w = 0U; w < 3U; w++)
    {
        uint32_t v = uid[w];
        for (uint32_t i = 0U; (i < 8U) && (n < max_chars); i++)
        {
            out[n] = (uint16_t)hex[(v >> 28) & 0xFU];
            v <<= 4;
            n++;
        }
    }
    return n;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    uint32_t chr_count = 0U;
    const uint32_t max_count = (uint32_t)(sizeof(desc_str) / sizeof(desc_str[0])) - 1U;

    /* LANGID is deliberately not checked (CCL-2 PRT-17): one language (0x0409) answers every LANGID, as in the vendor example. */
    (void)langid;
    if (index == STRID_LANGID)
    {
        desc_str[1] = 0x0409; /* English (US) */
        chr_count = 1U;
    }
    else if (index == STRID_SERIAL)
    {
        chr_count = serial_from_uid(&desc_str[1], max_count);
    }
    else if (index < STRID_COUNT)
    {
        const char *str = string_desc_arr[index];
        chr_count = (uint32_t)strlen(str);
        if (chr_count > max_count)
        {
            chr_count = max_count;
        }
        for (uint32_t i = 0U; i < chr_count; i++)
        {
            desc_str[1U + i] = (uint16_t)(uint8_t)str[i];
        }
    }
    else
    {
        return NULL; /* unknown index including 0xEE (MS OS 1.0): STALL */
    }
    desc_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | ((2U * chr_count) + 2U));
    return desc_str;
}
