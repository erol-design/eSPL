/* TinyUSB configuration of H735_SdUsbMsc (USB mass storage bridge to the SD card).
 * STM32H735: one OTG core (USB1 OTG_HS, 0x40040000) with its internal full-speed PHY on PA11 / PA12
 * (UM2679 CN14). The project is built with the STM32H743 CMSIS header, where TinyUSB maps rhport 0
 * to USB2 OTG_FS (absent on the H735) and rhport 1 to USB1 OTG_HS: the bridge uses rhport 1 at full
 * speed. */
#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

#ifdef __cplusplus
extern "C"
{
#endif

#define CFG_TUSB_MCU OPT_MCU_STM32H7
#define CFG_TUSB_OS OPT_OS_NONE
#define CFG_TUSB_DEBUG 0

#define BOARD_TUD_RHPORT 1
#define CFG_TUSB_RHPORT1_MODE (OPT_MODE_DEVICE | OPT_MODE_FULL_SPEED)
#define CFG_TUD_MAX_SPEED OPT_MODE_FULL_SPEED
#define CFG_TUD_ENABLED 1

/* slave (FIFO) mode, no DMA; VBUS not sensed (software session valid: the board is powered from the
 * ST-LINK USB) */
#define CFG_TUD_DWC2_DMA_ENABLE 0
#define CFG_TUD_VBUS_DETECT_HW 0

#define CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_ALIGN __attribute__((aligned(4)))

#define CFG_TUD_ENDPOINT0_SIZE 64

#define CFG_TUD_CDC 0
#define CFG_TUD_MSC 1
#define CFG_TUD_HID 0
#define CFG_TUD_MIDI 0
#define CFG_TUD_VENDOR 0

/* MSC transfer piece: 64 sectors (32 KiB; TinyUSB transfer length is 16 bit) per SD transfer, one
 * multi-block command each: small pieces make the card write slowly (one CMD25 + busy per piece) */
#define CFG_TUD_MSC_EP_BUFSIZE 32768

#define CFG_TUD_TASK_QUEUE_SZ 16

#ifdef __cplusplus
}
#endif

#endif /* TUSB_CONFIG_H */
