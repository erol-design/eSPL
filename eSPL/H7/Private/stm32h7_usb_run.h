#ifndef STM32H7_USB_RUN_H
#define STM32H7_USB_RUN_H
/* "USB OTG is running" for the RCC USB kernel clock selector (Docs/v0.11_USB_CRS_CONTRACT.md RCC-61, U-16 family, private). RCC
 * only READS the OTG registers; it never writes one and never calls a USB driver (the OTG core is driven by TinyUSB, outside the
 * SPL). Running: the OTG bus clock is on (the registers cannot be read otherwise) and the FS PHY is powered (OTG_GCCFG.PWRDWN = 1:
 * the core then uses the kernel clock selected by USBSEL). */
#include <stdint.h>
#include "stm32h7xx.h"

static inline uint32_t Usb_Running(void)
{
    uint32_t run = 0U;

    if (((RCC->AHB1ENR & RCC_AHB1ENR_USB1OTGHSEN) != 0U) && ((USB1_OTG_HS->GCCFG & USB_OTG_GCCFG_PWRDWN) != 0U))
    {
        run = 1U;
    }
    if (((RCC->AHB1ENR & RCC_AHB1ENR_USB2OTGHSEN) != 0U) && ((USB2_OTG_FS->GCCFG & USB_OTG_GCCFG_PWRDWN) != 0U))
    {
        run = 1U;
    }
    return run;
}

#endif /* STM32H7_USB_RUN_H */
