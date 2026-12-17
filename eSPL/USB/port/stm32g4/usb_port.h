/* USB port interface - each family provides the same header name in its own folder
 * (port/<family>/usb_port.h). common/ and the application know only this interface.
 *
 * STM32G4 port: USB FS device block (TinyUSB stm32_fsdev), 48 MHz HSI48 + CRS
 * (USB SOF sync, crystal-less), DM PA11 / DP PA12, DP pull-up on chip.
 * SYSCLK/HCLK setup is not the port's job: the application (board) does it, the port only sets up
 * the USB clock domain. */
#ifndef USB_PORT_H
#define USB_PORT_H

#include <stdint.h>

/* Failure step numbers (0 = success). The application writes them to its own fault record;
 * the port does not try recovery, the step is left unfinished. */
#define USB_PORT_OK               0u
#define USB_PORT_ERR_GPIO_CLOCK   30u
#define USB_PORT_ERR_GPIO_PINS    31u
#define USB_PORT_ERR_HSI48_START  32u
#define USB_PORT_ERR_HSI48_READY  33u
#define USB_PORT_ERR_CLK48_SELECT 34u
#define USB_PORT_ERR_CRS_CLOCK    35u
#define USB_PORT_ERR_CRS_CONFIG   36u /* CRS_Config: e.g. CEN already 1 (CFGR write-protected) */
#define USB_PORT_ERR_CRS_ENABLE   37u
#define USB_PORT_ERR_USB_CLOCK    38u

/* Enables HSI48, CLK48 selection, CRS and the USB bus clock, prepares the pins.
 * Called once, before tusb_init(). */
uint32_t usb_port_init(void);

/* Called from the main loop: counts and clears the CRS error flags (no recovery). */
void usb_port_poll(void);

/* Number of CRS errors seen by usb_port_poll (ERRF/SYNCERR/SYNCMISS/TRIMOVF). */
uint32_t usb_port_crs_error_count(void);

/* 96 bit unique ID for the serial number. */
void usb_port_get_uid(uint32_t uid[3]);

#endif /* USB_PORT_H */
