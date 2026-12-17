/* Zero-copy bulk stream class for TinyUSB. Description and rules: usb_zc_stream.h */
#include <stddef.h>
#include "usb_zc_stream.h"

#if (USB_ZCS_QUEUE_DEPTH < 1U) || (USB_ZCS_QUEUE_DEPTH > 255U)
#error "USB_ZCS_QUEUE_DEPTH must be 1 .. 255"
#endif

typedef struct
{
    const uint8_t *buf;
    uint16_t len;
} zcs_item_t;

static zcs_item_t s_q[USB_ZCS_QUEUE_DEPTH];
static uint8_t s_head;  /* oldest item: the one in transfer when s_busy */
static uint8_t s_count; /* items in the queue, the one in transfer included */
static uint8_t s_busy;  /* the head item is in transfer */
static uint8_t s_rhport;
static uint8_t s_ep_out;
static uint8_t s_ep_in;
static usb_zcs_tx_done_cb_t s_tx_done;
static usb_zcs_rx_cb_t s_rx;
static usb_zcs_stats_t s_st;
TU_ATTR_ALIGNED(4) static uint8_t s_rx_buf[USB_ZCS_RX_BUF_SIZE];

/* head item back to the application */
static void q_pop_report(bool ok, uint32_t n)
{
    zcs_item_t it = s_q[s_head];

    s_head = (uint8_t)((s_head + 1U) % USB_ZCS_QUEUE_DEPTH);
    s_count--;
    s_busy = 0U;
    if (ok)
    {
        s_st.completed++;
        s_st.tx_bytes += n;
    }
    else
    {
        s_st.failed++;
    }
    if (s_tx_done != NULL)
    {
        s_tx_done(it.buf, it.len, ok);
    }
}

/* start the head item; an item that cannot be started is reported failed and the next one is tried */
static void q_kick(void)
{
    while ((s_busy == 0U) && (s_count != 0U) && (s_ep_in != 0U))
    {
        /* IN: the controller only reads the buffer (usbd_edpt_xfer takes a non-const pointer for both directions) */
        if (usbd_edpt_xfer(s_rhport, s_ep_in, (uint8_t *)(uintptr_t)s_q[s_head].buf, s_q[s_head].len, false))
        {
            s_busy = 1U;
        }
        else
        {
            q_pop_report(false, 0U);
        }
    }
}

/* every queued buffer back as failed (bus reset, interface closed) */
static void q_flush(void)
{
    while (s_count != 0U)
    {
        q_pop_report(false, 0U);
    }
}

static void rx_arm(void)
{
    if ((s_ep_out != 0U) && !usbd_edpt_xfer(s_rhport, s_ep_out, s_rx_buf, (uint16_t)sizeof(s_rx_buf), false))
    {
        s_st.rx_failed++;
    }
}

static void zcs_init(void)
{
    s_head = 0U;
    s_count = 0U;
    s_busy = 0U;
    s_ep_out = 0U;
    s_ep_in = 0U;
}

static bool zcs_deinit(void)
{
    zcs_init();
    return true;
}

static void zcs_reset(uint8_t rhport)
{
    (void)rhport;
    s_ep_out = 0U;
    s_ep_in = 0U;
    q_flush();
}

static uint16_t zcs_open(uint8_t rhport, const tusb_desc_interface_t *itf, uint16_t max_len)
{
    uint16_t len = (uint16_t)(sizeof(tusb_desc_interface_t) + (2U * sizeof(tusb_desc_endpoint_t)));

    TU_VERIFY((itf->bInterfaceClass == TUSB_CLASS_VENDOR_SPECIFIC) && (itf->bNumEndpoints == 2U) && (max_len >= len), 0);
    TU_VERIFY(s_ep_in == 0U, 0); /* one stream interface */
    TU_VERIFY(usbd_open_edpt_pair(rhport, tu_desc_next(itf), 2U, TUSB_XFER_BULK, &s_ep_out, &s_ep_in), 0);
    s_rhport = rhport;
    rx_arm();
    q_kick(); /* buffers submitted before the interface was opened are refused, the queue is empty here */
    return len;
}

static bool zcs_control(uint8_t rhport, uint8_t stage, const tusb_control_request_t *request)
{
    (void)rhport;
    (void)stage;
    (void)request;
    return false; /* vendor requests stay in tud_vendor_control_xfer_cb of the application */
}

static bool zcs_xfer(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    (void)rhport;
    if ((ep_addr == s_ep_in) && (s_busy != 0U))
    {
        bool ok = (result == XFER_RESULT_SUCCESS) && (xferred_bytes == s_q[s_head].len);

        q_pop_report(ok, xferred_bytes);
        q_kick();
        return true;
    }
    if (ep_addr == s_ep_out)
    {
        if (result == XFER_RESULT_SUCCESS)
        {
            s_st.rx_bytes += xferred_bytes;
            if (s_rx != NULL)
            {
                s_rx(s_rx_buf, xferred_bytes);
            }
            else
            {
                s_st.rx_dropped += xferred_bytes;
            }
        }
        else
        {
            s_st.rx_failed++;
        }
        rx_arm();
        return true;
    }
    return false;
}

static const usbd_class_driver_t k_zcs_driver = {
#if CFG_TUSB_DEBUG >= 2
    .name = "ZCS",
#else
    .name = NULL,
#endif
    .init = zcs_init,
    .deinit = zcs_deinit,
    .reset = zcs_reset,
    .open = zcs_open,
    .control_xfer_cb = zcs_control,
    .xfer_cb = zcs_xfer,
    .xfer_isr = NULL,
    .sof = NULL,
};

const usbd_class_driver_t *usb_zcs_driver(void)
{
    return &k_zcs_driver;
}

void usb_zcs_set_callbacks(usb_zcs_tx_done_cb_t tx_done, usb_zcs_rx_cb_t rx)
{
    s_tx_done = tx_done;
    s_rx = rx;
}

bool usb_zcs_mounted(void)
{
    return s_ep_in != 0U;
}

bool usb_zcs_submit(const void *buf, uint16_t len)
{
    if ((s_ep_in == 0U) || (s_count >= USB_ZCS_QUEUE_DEPTH) || ((buf == NULL) && (len != 0U)))
    {
        s_st.refused++;
        return false;
    }
    if (((uintptr_t)buf & 3U) != 0U)
    {
        s_st.unaligned++;
    }
    s_q[(s_head + s_count) % USB_ZCS_QUEUE_DEPTH].buf = (const uint8_t *)buf;
    s_q[(s_head + s_count) % USB_ZCS_QUEUE_DEPTH].len = len;
    s_count++;
    s_st.submitted++;
    q_kick();
    return true;
}

uint32_t usb_zcs_free(void)
{
    return USB_ZCS_QUEUE_DEPTH - (uint32_t)s_count;
}

const usb_zcs_stats_t *usb_zcs_stats(void)
{
    return &s_st;
}
