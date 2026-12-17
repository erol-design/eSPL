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

/* Software FIFOs (RAM). In MCAN the host packs frames; 512 B in each direction
 * gives a buffer of a few full packets. The size measurement was made with these values. */
#define CFG_TUD_VENDOR_EPSIZE     64
#define CFG_TUD_VENDOR_RX_BUFSIZE 512
#define CFG_TUD_VENDOR_TX_BUFSIZE 512

#ifdef __cplusplus
}
#endif

#endif /* TUSB_CONFIG_H */
