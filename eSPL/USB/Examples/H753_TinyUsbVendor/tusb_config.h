/* TinyUSB 0.21.0 configuration - vendor (MCAN-like) example.
 * EP0 (control, 64 B) + EP1 bulk OUT (64 B) + EP1 bulk IN (64 B).
 * No RTOS: tud_task() is called from the main loop, the interrupt only queues the event.
 * Family-dependent settings (CFG_TUSB_MCU, speed) come from usb_port_config.h of the selected port. */
#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

#include "usb_port_config.h"
#include "usb_app_config.h" /* USB_APP_EP_SIZE: descriptor and TinyUSB packet size from a single source (CCL-2 YAP-03) */

#define CFG_TUSB_OS               OPT_OS_NONE
#define CFG_TUSB_DEBUG            0

#define CFG_TUD_ENABLED           1

#define CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_ALIGN        __attribute__((aligned(4)))

#define CFG_TUD_ENDPOINT0_SIZE    64

/* Vendor class only (counterpart of usbd_auc in MCAN). */
#define CFG_TUD_CDC               0
#define CFG_TUD_MSC               0
#define CFG_TUD_HID               0
#define CFG_TUD_MIDI              0
#define CFG_TUD_VENDOR            1

/* Software FIFOs and transfer sizes (bulk throughput, H7 test plan C5, 2026-11-25). 4 KB FIFOs in each direction; one TinyUSB
 * transfer moves up to 2 KB (32 packets) instead of one 64 B packet, so the per-transfer work (interrupt, event, re-arm in
 * tud_task) is paid once per 32 packets. RX_NEED_ZLP enables the multi-packet OUT transfer: in dwc2 slave mode every OUT packet is
 * copied straight into the stream FIFO when it arrives, so the application reads it without waiting for the transfer end, and
 * host writes that are a multiple of 64 B without a ZLP are still delivered at once (usbtest sizes, ZLP off and on).
 * Measured at 400 MHz (EXAMPLE_FAST_CLOCK), MiB/s: 64 B transfers + 512 B FIFOs OUT 0.63 / IN 1.02 / loopback 0.41 each way;
 * 512 B transfers + 2 KB FIFOs 0.94 / 1.05 / 0.50; 2 KB transfers + 4 KB FIFOs 1.02 / 1.05 / 0.52 (1.07 / 1.10 MB/s decimal,
 * ~17 packets per 1 ms frame: the limit seen with this Windows host; overlapped host requests, RAW_IO, IN double buffering and a
 * larger dwc2 RX FIFO gave no further gain). Cost: +9 KB RAM against the 512 B setup. */
#define CFG_TUD_VENDOR_EPSIZE      USB_APP_EP_SIZE
#define CFG_TUD_VENDOR_RX_BUFSIZE  4096
#define CFG_TUD_VENDOR_TX_BUFSIZE  4096
#define CFG_TUD_VENDOR_RX_EPSIZE   2048
#define CFG_TUD_VENDOR_TX_EPSIZE   2048
#define CFG_TUD_VENDOR_RX_NEED_ZLP 1

/* Interrupt -> tud_task event queue (_usbd_q, usbd.c; CCL-2 KSM-17). If the queue is full the event is dropped by TU_ASSERT and,
 * with CFG_TUSB_DEBUG 0, counted nowhere: the size must exceed the most events that can accumulate between two tud_task calls.
 * Upper bound: since each endpoint is re-armed inside tud_task, at most one transfer-complete event per endpoint (EP0 IN, EP0 OUT,
 * 0x01, 0x81 = 4) + one SETUP + bus events (reset, suspend, resume, disconnect: at most 4); the SOF event is off
 * (the vendor class does not call dcd_sof_enable). Total <= 9; TinyUSB default 16. 32: margin for a repeated reset / suspend
 * storm during the longest loop step (vcp_status, ~33 ms); cost 16 x 12 B = 192 B RAM. */
#define CFG_TUD_TASK_QUEUE_SZ     32

#ifdef __cplusplus
}
#endif

#endif /* TUSB_CONFIG_H */
