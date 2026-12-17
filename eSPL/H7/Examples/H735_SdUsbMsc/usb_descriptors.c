/* USB descriptors of H735_SdUsbMsc: one mass storage interface (bulk-only transport, SCSI
 * transparent), full speed. */
#include <string.h>
#include "tusb.h"

#define USB_VID 0xCAFEu
#define USB_PID                                                                                    \
    0x4A4Bu /* not the PID of the H753 examples: Windows caches the interfaces per VID / PID */
#define EP_MSC_OUT 0x01u
#define EP_MSC_IN 0x81u
#define EP_SIZE 64u

enum
{
    STR_LANGID = 0,
    STR_MANUFACTURER,
    STR_PRODUCT,
    STR_SERIAL,
    STR_MSC,
    STR_COUNT
};

static tusb_desc_device_t const desc_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = 0x00,
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USB_VID,
    .idProduct = USB_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = STR_MANUFACTURER,
    .iProduct = STR_PRODUCT,
    .iSerialNumber = STR_SERIAL,
    .bNumConfigurations = 0x01,
};

uint8_t const *tud_descriptor_device_cb(void)
{
    return (uint8_t const *)&desc_device;
}

#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_MSC_DESC_LEN)

static uint8_t const desc_configuration[] = {
    /* self powered (ST-LINK USB), 0 mA from the bus */
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, CONFIG_TOTAL_LEN, TUSB_DESC_CONFIG_ATT_SELF_POWERED, 0),
    TUD_MSC_DESCRIPTOR(0, STR_MSC, EP_MSC_OUT, EP_MSC_IN, EP_SIZE),
};

uint8_t const *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index; /* one configuration */
    return desc_configuration;
}

static char const *const string_desc[STR_COUNT] = {
    "",                  /* language id, built below */
    "Autometry",         /* manufacturer */
    "eSPL H735 SD Card", /* product */
    NULL,                /* serial: from the device unique id */
    "eSPL SD MSC",       /* interface */
};

static uint16_t desc_str[33];

/* 96-bit unique id (RM0468: 0x1FF1E800) as 24 hex digits */
static uint8_t serial_string(uint16_t *dst)
{
    static char const hex[] = "0123456789ABCDEF";
    volatile uint32_t const *uid = (volatile uint32_t const *)0x1FF1E800UL;
    uint8_t n = 0U;
    uint32_t w;
    uint32_t i;
    uint32_t k;

    for (i = 0U; i < 3U; i++)
    {
        w = uid[i];
        for (k = 0U; k < 8U; k++)
        {
            dst[n] = (uint16_t)hex[(w >> 28U) & 0xFU];
            n++;
            w <<= 4U;
        }
    }
    return n;
}

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    uint8_t chr_count = 0U;

    (void)langid; /* English only */
    if (index == STR_LANGID)
    {
        desc_str[1] = 0x0409;
        chr_count = 1U;
    }
    else if (index == STR_SERIAL)
    {
        chr_count = serial_string(&desc_str[1]);
    }
    else if (index < STR_COUNT)
    {
        char const *str = string_desc[index];
        size_t len = strlen(str);
        size_t i;

        if (len > 31U)
        {
            len = 31U;
        }
        for (i = 0U; i < len; i++)
        {
            desc_str[1U + i] = (uint16_t)(uint8_t)str[i];
        }
        chr_count = (uint8_t)len;
    }
    else
    {
        return NULL;
    }
    desc_str[0] =
        (uint16_t)(((uint16_t)TUSB_DESC_STRING << 8U) | (uint16_t)((2U * chr_count) + 2U));
    return desc_str;
}
