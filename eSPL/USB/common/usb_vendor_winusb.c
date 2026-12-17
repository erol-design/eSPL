/* Family-independent vendor + WinUSB descriptors. Description: usb_vendor_winusb.h */
#include <string.h>
#include "tusb.h"
#include "usb_app_config.h"
#include "usb_port.h"
#include "usb_vendor_winusb.h"

#if !defined(USB_APP_VID) || !defined(USB_APP_PID) || !defined(USB_APP_INTERFACE_GUID)
#error "usb_app_config.h: USB_APP_VID, USB_APP_PID ve USB_APP_INTERFACE_GUID tanimlanmali"
#endif

enum
{
    ITF_NUM_VENDOR = 0,
    ITF_NUM_TOTAL
};

/* ---- Device ---- */
static const tusb_desc_device_t desc_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0210, /* >= 2.1 for BOS */
    .bDeviceClass = 0x00,
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USB_APP_VID,
    .idProduct = USB_APP_PID,
    .bcdDevice = USB_APP_BCD_DEVICE,
    .iManufacturer = 0x01,
    .iProduct = 0x02,
    .iSerialNumber = 0x03,
    .bNumConfigurations = 0x01,
};

const uint8_t *tud_descriptor_device_cb(void)
{
    return (const uint8_t *)&desc_device;
}

/* ---- Configuration ---- */
#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_VENDOR_DESC_LEN)

/* Remote wakeup is optional (off by default). If the port does not support it, the build stops:
 * on G4 ERRATA ES0431 2.16.1 / ES0430 2.20.1 / ES0523 2.16.1
 * (see port/stm32g4/usb_port_config.h). */
#ifndef USB_APP_REMOTE_WAKEUP
#define USB_APP_REMOTE_WAKEUP 0
#endif
#if (USB_APP_REMOTE_WAKEUP != 0) && (!defined(USB_PORT_REMOTE_WAKEUP_SUPPORTED) || (USB_PORT_REMOTE_WAKEUP_SUPPORTED == 0))
#error "USB_APP_REMOTE_WAKEUP=1 ama bu port remote wakeup desteklemiyor (errata workaround yok)"
#endif
/* Power source: with USB_APP_SELF_POWERED = 1 the configuration descriptor reports self-powered (default 0: bus-powered;
 * CCL-2 off-checklist observation: the H753 board is self-powered, the descriptor said bus-powered 100 mA). */
#ifndef USB_APP_SELF_POWERED
#define USB_APP_SELF_POWERED 0
#endif
#define CONFIG_ATTRIBUTES (((USB_APP_REMOTE_WAKEUP != 0) ? TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP : 0x00) | \
                           ((USB_APP_SELF_POWERED != 0) ? TUSB_DESC_CONFIG_ATT_SELF_POWERED : 0x00))

static const uint8_t desc_configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, CONFIG_ATTRIBUTES, USB_APP_MAX_POWER_MA),
    TUD_VENDOR_DESCRIPTOR(ITF_NUM_VENDOR, 4, USB_APP_EP_OUT, USB_APP_EP_IN, USB_APP_EP_SIZE),
};
/* wTotalLength is written by hand from the descriptor lengths: checked against the array (CCL-2 YAP-03) */
TU_VERIFY_STATIC(sizeof(desc_configuration) == CONFIG_TOTAL_LEN, "CONFIG_TOTAL_LEN != configuration descriptor size");

/* High-speed build on a full-speed link (full-speed host or hub): USB_APP_EP_SIZE 512 is not a full-speed bulk size
 * (8 / 16 / 32 / 64), so the full-speed link gets the same configuration with 64-byte bulk endpoints. Until 2026-12-09
 * the 512 configuration was served at both speeds. Full-speed builds (G4, H7: USB_APP_EP_SIZE 64) are unchanged. */
#ifndef USB_APP_FS_LINK_CONFIG /* -DUSB_APP_FS_LINK_CONFIG=0: the behaviour before 2026-12-09 (board before / after) */
#define USB_APP_FS_LINK_CONFIG (TUD_OPT_HIGH_SPEED && (USB_APP_EP_SIZE > 64))
#endif
#if USB_APP_FS_LINK_CONFIG
static const uint8_t desc_configuration_fs[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, CONFIG_ATTRIBUTES, USB_APP_MAX_POWER_MA),
    TUD_VENDOR_DESCRIPTOR(ITF_NUM_VENDOR, 4, USB_APP_EP_OUT, USB_APP_EP_IN, 64),
};
TU_VERIFY_STATIC(sizeof(desc_configuration_fs) == CONFIG_TOTAL_LEN, "CONFIG_TOTAL_LEN != full-speed configuration size");
#endif

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    /* single configuration (bNumConfigurations = 1): any other index STALLs (CCL-2 PRT-17) */
    if (index != 0U)
    {
        return NULL;
    }
#if USB_APP_FS_LINK_CONFIG
    if (tud_speed_get() != TUSB_SPEED_HIGH)
    {
        return desc_configuration_fs;
    }
#endif
    return desc_configuration;
}

/* ---- BOS + MS OS 2.0 ---- */
#define MS_OS_20_DESC_LEN 0xA2u /* set header 10 + compatible ID 20 + registry property 132 (device scope, no subset header) */
#define BOS_TOTAL_LEN     (TUD_BOS_DESC_LEN + TUD_BOS_MICROSOFT_OS_DESC_LEN)
#define GUID_CHARS        38u /* "{" + 36 + "}" */
#define GUID_OFFSET       (MS_OS_20_DESC_LEN - (GUID_CHARS + 2u) * 2u) /* + two NUL characters */

static const uint8_t desc_bos[] = {
    TUD_BOS_DESCRIPTOR(BOS_TOTAL_LEN, 1),
    TUD_BOS_MS_OS_20_DESCRIPTOR(MS_OS_20_DESC_LEN, USB_WINUSB_VENDOR_CODE),
};
TU_VERIFY_STATIC(sizeof(desc_bos) == BOS_TOTAL_LEN, "BOS_TOTAL_LEN != BOS descriptor size"); /* CCL-2 YAP-03 */

const uint8_t *tud_descriptor_bos_cb(void)
{
    return desc_bos;
}

TU_VERIFY_STATIC(sizeof(USB_APP_INTERFACE_GUID) == ((size_t)GUID_CHARS + 1u), "USB_APP_INTERFACE_GUID 38 karakter olmali");

/* Bytes other than the GUID are constant. The GUID is filled in as UTF-16 on the first request
 * (there is no macro that converts an ASCII GUID to UTF-16 at compile time). */
static uint8_t desc_ms_os_20[MS_OS_20_DESC_LEN] = {
    /* Set header: length, type, Windows version (8.1), total length */
    U16_TO_U8S_LE(0x000A), U16_TO_U8S_LE(MS_OS_20_SET_HEADER_DESCRIPTOR),
    U32_TO_U8S_LE(0x06030000), U16_TO_U8S_LE(MS_OS_20_DESC_LEN),

    /* Single-interface (non-composite) device: Compatible ID and the registry property are in DEVICE scope, no configuration /
     * function subset header (Windows may not apply the properties inside a subset on a non-composite device; with the subset
     * version the driver did not bind on the board, Error 28). */

    /* Compatible ID = WINUSB */
    U16_TO_U8S_LE(0x0014), U16_TO_U8S_LE(MS_OS_20_FEATURE_COMPATBLE_ID),
    'W', 'I', 'N', 'U', 'S', 'B', 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,

    /* Registry property: DeviceInterfaceGUIDs (REG_MULTI_SZ) */
    U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x0A - 0x14),
    U16_TO_U8S_LE(MS_OS_20_FEATURE_REG_PROPERTY),
    U16_TO_U8S_LE(0x0007), U16_TO_U8S_LE(0x002A),
    'D', 0, 'e', 0, 'v', 0, 'i', 0, 'c', 0, 'e', 0, 'I', 0, 'n', 0, 't', 0, 'e', 0,
    'r', 0, 'f', 0, 'a', 0, 'c', 0, 'e', 0, 'G', 0, 'U', 0, 'I', 0, 'D', 0, 's', 0, 0, 0,
    U16_TO_U8S_LE((GUID_CHARS + 2u) * 2u), /* property data length: GUID + two NULs, UTF-16 */
    /* GUID_OFFSET: 38 UTF-16 characters + two NULs; starts as zeros, filled on the first request */
};

TU_VERIFY_STATIC(GUID_OFFSET == 0x0A + 0x14 + 0x08 + 0x2A + 0x02, "MS OS 2.0 yerlesimi");

static void fill_guid(void)
{
    static bool done;
    static const char guid[] = USB_APP_INTERFACE_GUID;

    if (!done)
    {
        for (uint32_t i = 0U; i < GUID_CHARS; i++)
        {
            desc_ms_os_20[GUID_OFFSET + (2U * i)] = (uint8_t)guid[i];
            desc_ms_os_20[GUID_OFFSET + (2U * i) + 1U] = 0U;
        }
        done = true; /* the trailing 4 NUL bytes are already zero in the array */
    }
}

bool usb_winusb_control_xfer(uint8_t rhport, uint8_t stage, const tusb_control_request_t *request)
{
    /* MS OS 2.0 request: vendor type, device-to-host (IN) direction, recipient device. An OUT request could overwrite the
     * desc_ms_os_20 buffer in RAM via tud_control_xfer (CCL-2 off-checklist observation): direction and recipient are checked. */
    if ((request->bmRequestType_bit.type != TUSB_REQ_TYPE_VENDOR) ||
        (request->bmRequestType_bit.direction != TUSB_DIR_IN) ||
        (request->bmRequestType_bit.recipient != TUSB_REQ_RCPT_DEVICE) ||
        (request->bRequest != USB_WINUSB_VENDOR_CODE))
    {
        return false;
    }
    if (stage != CONTROL_STAGE_SETUP)
    {
        return true; /* nothing to do in the DATA/ACK stage */
    }
    /* MS OS 2.0 descriptor request: wValue 0, wIndex 7 (MS_OS_20_DESCRIPTOR_INDEX); other values STALL (CCL-2 PRT-17, G16) */
    if ((request->wValue != 0U) || (request->wIndex != 7U))
    {
        return false;
    }
    fill_guid();
    return tud_control_xfer(rhport, request, desc_ms_os_20, MS_OS_20_DESC_LEN);
}

/* ---- Strings ---- */
enum
{
    STRID_LANGID = 0,
    STRID_MANUFACTURER,
    STRID_PRODUCT,
    STRID_SERIAL,
    STRID_VENDOR_ITF,
    STRID_COUNT
};

static const char *const string_desc_arr[STRID_COUNT] = {
    NULL, /* LANGID separately */
    USB_APP_MANUFACTURER,
    USB_APP_PRODUCT,
    NULL, /* serial number: 96 bit UID from the port */
    USB_APP_INTERFACE_NAME,
};

static uint16_t desc_str[1U + 32U];

/* 96 bit UID -> 24 hexadecimal characters. */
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

    /* LANGID is deliberately not checked (CCL-2 PRT-17): the device has one language (0x0409, index 0) and answers every
     * LANGID with it. USB 2.0 9.6.7 lets a host ask with any LANGID it read from index 0; some hosts ask with 0. Refusing other
     * values would only turn a harmless request into a STALL. */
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

    desc_str[0] = (uint16_t)(((uint32_t)TUSB_DESC_STRING << 8) | ((2U * (uint32_t)chr_count) + 2U));
    return desc_str;
}
