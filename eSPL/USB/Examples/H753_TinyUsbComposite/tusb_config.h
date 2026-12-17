/* TinyUSB 0.21.0 configuration - composite example: CDC ACM (virtual COM port) + MSC (RAM disk) + HID (keyboard).
 * All three classes have in-box Windows drivers (usbser.sys, USBSTOR / disk.sys, kbdhid.sys): no driver installation.
 * No RTOS: tud_task() is called from the main loop, the interrupt only queues the event.
 * Family-dependent settings (CFG_TUSB_MCU, speed) come from usb_port_config.h of the selected port. */
#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

#include "usb_port_config.h"
#include "usb_app_config.h" /* endpoint sizes: descriptor and TinyUSB from a single source (CCL-2 YAP-03) */

#define CFG_TUSB_OS               OPT_OS_NONE
#define CFG_TUSB_DEBUG            0

#define CFG_TUD_ENABLED           1

#define CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_ALIGN        __attribute__((aligned(4)))

#define CFG_TUD_ENDPOINT0_SIZE    64

#define CFG_TUD_CDC               1
#define CFG_TUD_MSC               1
#define CFG_TUD_HID               1
#define CFG_TUD_MIDI              0
#define CFG_TUD_VENDOR            0

/* CDC: the command shell needs little buffering; the TX FIFO holds the longest answer ('stat', about 300 B) so it is written in
 * one go. */
#define CFG_TUD_CDC_RX_BUFSIZE    256
#define CFG_TUD_CDC_TX_BUFSIZE    512
#define CFG_TUD_CDC_EP_BUFSIZE    USB_APP_EP_SIZE
/* The TX FIFO is never overwritten (TinyUSB default 1: overwritable while DTR is 0). With the dwc2 slave driver the OTG
 * interrupt feeds an armed IN transfer straight from this FIFO; an overwrite moved wr_idx onto rd_idx under bytes the interrupt
 * was still sending (CCL-2 KSM-29, G19). Without a terminal, answers that do not fit are dropped and counted by the shell. */
#define CFG_TUD_CDC_TX_OVERWRITABLE_IF_NOT_CONNECTED 0

/* MSC: one 512 B sector per read / write callback (the RAM disk sector size). */
#define CFG_TUD_MSC_EP_BUFSIZE    512

/* HID: boot keyboard report (8 B). */
#define CFG_TUD_HID_EP_BUFSIZE    USB_APP_HID_EP_SIZE

/* Interrupt -> tud_task event queue (_usbd_q, usbd.c; CCL-2 KSM-17). Upper bound between two tud_task calls: one transfer-complete
 * event per endpoint (EP0 IN / OUT, CDC notify / OUT / IN, MSC OUT / IN, HID IN = 8) + one SETUP + bus events (reset, suspend,
 * resume, disconnect: at most 4) = 13; 32 leaves margin for a reset / suspend storm during the longest loop step. */
#define CFG_TUD_TASK_QUEUE_SZ     32

#ifdef __cplusplus
}
#endif

#endif /* TUSB_CONFIG_H */
