/* Zero-copy bulk stream class for TinyUSB (family independent): the application hands its own buffers to the bulk IN
 * endpoint of the vendor interface; the device controller (DMA or programmed I/O of the port) reads them in place.
 * Neither this module nor TinyUSB copies the data.
 *
 * Why: the TinyUSB vendor class copies every byte twice on the way to the host (tud_vendor_write into its FIFO, then the
 * FIFO into the endpoint buffer). On the M467 (200 MHz Cortex-M4F, HSUSBD) these copies were about 60 % of the CPU
 * load of a stream: 4 MB/s took 6.3 % CPU with the vendor class and 2.4 % with this path; full speed 36.4 MiB/s at 51 %
 * against 44.6 MiB/s at 24.5 % (eSPL/M467/Examples/M467_UsbTest/README.md "Zero-copy source", 2026-12-10).
 *
 * Use:
 *   - usbd_app_driver_get_cb() returns usb_zcs_driver(): application drivers are opened before the built-in ones, so
 *     this class takes the vendor interface (class 0xFF, one bulk OUT + one bulk IN, e.g. usb_vendor_winusb.c) and the
 *     TinyUSB vendor class stays unused (CFG_TUD_VENDOR may be 0).
 *   - usb_zcs_set_callbacks() before tusb_init(): tx_done gets every submitted buffer back, rx gets OUT packets.
 *   - usb_zcs_submit(buf, len) queues a buffer for the host; up to USB_ZCS_QUEUE_DEPTH buffers wait, one is in
 *     transfer. A producer (ADC / SD DMA, computation) fills buffer A while buffer B goes out (ping-pong) and submits it
 *     again from tx_done.
 *
 * Rules:
 *   - Context: usb_zcs_submit() and the callbacks run in the context of tud_task() (main loop or the USB task), never in
 *     an interrupt. The queue has no lock: the class callbacks of TinyUSB run in tud_task() too.
 *   - Buffer ownership: from usb_zcs_submit() until its tx_done the buffer belongs to the controller: the application
 *     does not write it. tx_done(ok == false) also returns it (bus reset, interface closed, transfer not started or
 *     failed); the stream is then broken and the failure stays visible in usb_zcs_stats() (no silent retry).
 *   - Alignment: a buffer at a 4-byte boundary keeps the DMA path of the M460 HSUSBD driver; an unaligned one is sent by
 *     programmed I/O (correct, slower; counted in stats.unaligned).
 *   - Length: 1..65535 bytes. Back-to-back buffers whose length is a multiple of the max packet size form one
 *     continuous stream for the host. A buffer with a short last packet ends a host read. No zero-length packet is sent
 *     automatically: if the host must see the end of a message whose length is a multiple of the max packet size, the
 *     application submits a buffer of length 0 behind it (allowed: len 0 sends a ZLP).
 *   - OUT: received packets go to the rx callback (pointer into the module's own packet buffer, valid only during the
 *     call); without a callback the data is dropped (counted). */
#ifndef USB_ZC_STREAM_H
#define USB_ZC_STREAM_H

#include <stdbool.h>
#include <stdint.h>
#include "tusb.h"
#include "device/usbd_pvt.h"

/* buffers waiting behind the one in transfer + 1 (the one in transfer); 2 is enough for ping-pong */
#ifndef USB_ZCS_QUEUE_DEPTH
#define USB_ZCS_QUEUE_DEPTH 4U
#endif
/* OUT packet buffer: the max packet size of the bulk OUT endpoint (512 at high speed) */
#ifndef USB_ZCS_RX_BUF_SIZE
#define USB_ZCS_RX_BUF_SIZE 512U
#endif

/* buffer back from the controller: ok true = all len bytes accepted by the host, false = not sent or not complete */
typedef void (*usb_zcs_tx_done_cb_t)(const void *buf, uint16_t len, bool ok);
/* OUT data packet (len 0: zero-length packet); data valid only during the call */
typedef void (*usb_zcs_rx_cb_t)(const uint8_t *data, uint32_t len);

typedef struct
{
    uint32_t submitted;  /* buffers accepted by usb_zcs_submit */
    uint32_t refused;    /* usb_zcs_submit refused: not mounted, queue full */
    uint32_t completed;  /* tx_done with ok true */
    uint32_t failed;     /* tx_done with ok false */
    uint32_t unaligned;  /* buffers not at a 4-byte boundary (programmed I/O on the M460) */
    uint32_t tx_bytes;   /* bytes of completed buffers */
    uint32_t rx_bytes;   /* OUT bytes received */
    uint32_t rx_dropped; /* OUT bytes without an rx callback */
    uint32_t rx_failed;  /* OUT request not started or not successful */
} usb_zcs_stats_t;

/* class driver for usbd_app_driver_get_cb */
const usbd_class_driver_t *usb_zcs_driver(void);

/* callbacks (NULL allowed); call before tusb_init or while not mounted */
void usb_zcs_set_callbacks(usb_zcs_tx_done_cb_t tx_done, usb_zcs_rx_cb_t rx);

/* interface opened by the host (SET_CONFIGURATION) */
bool usb_zcs_mounted(void);

/* queue buf (len bytes, 0..65535) for the host; false: not mounted or queue full (buffer not taken, no tx_done) */
bool usb_zcs_submit(const void *buf, uint16_t len);

/* free queue places (0..USB_ZCS_QUEUE_DEPTH) */
uint32_t usb_zcs_free(void);

/* counters since start-up */
const usb_zcs_stats_t *usb_zcs_stats(void);

#endif /* USB_ZC_STREAM_H */
