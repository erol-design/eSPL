/* STM32G4 USB port. Description: usb_port.h
 *
 * CRS: SPL stm32g4_crs module (eSPL/G4/Docs/v0.13_CRS_CONTRACT.md). Starting HSI48
 * and enabling the CRS bus clock is, by contract, the caller's (this port's) job. */
#include <stdint.h>
#include "stm32g4xx.h"
#include "stm32g4_status.h"
#include "stm32g4_rcc.h"
#include "stm32g4_gpio.h"
#include "stm32g4_crs.h"
#include "tusb.h"
#include "usb_port.h"

#define HSI48_READY_POLLS 100000U

static uint32_t s_crs_errors;

/* TinyUSB interrupts: on G4 fsdev enables the USB_HP and USB_LP lines. */
void USB_HP_IRQHandler(void)
{
    tud_int_handler(0);
}

void USB_LP_IRQHandler(void)
{
    tud_int_handler(0);
}

uint32_t usb_port_init(void)
{
    GPIO_InitTypeDef g;
    uint8_t ready = 0U;
    uint32_t i;

    /* PA11/PA12: analog (reset value). With USB enabled the USB block drives DM/DP;
     * no AF selection needed. NOT VERIFIED: confirm from the RM0440 / DS12589 pin table. */
    if (RCC_GpioClockEnable(GPIOA) != SPL_OK)
    {
        return USB_PORT_ERR_GPIO_CLOCK;
    }
    GPIO_StructInit(&g);
    g.pins = (1U << 11) | (1U << 12);
    g.mode = GPIO_MODE_ANALOG;
    g.pull = GPIO_NO_PULL;
    if (GPIO_Init(GPIOA, &g) != SPL_OK)
    {
        return USB_PORT_ERR_GPIO_PINS;
    }

    if (RCC_StartOsc(RCC_OSC_HSI48) != SPL_OK)
    {
        return USB_PORT_ERR_HSI48_START;
    }
    for (i = 0U; i < HSI48_READY_POLLS; i++)
    {
        if ((RCC_GetOscReady(RCC_OSC_HSI48, &ready) == SPL_OK) && (ready != 0U))
        {
            break;
        }
    }
    if (ready == 0U)
    {
        return USB_PORT_ERR_HSI48_READY;
    }
    if (RCC_SetKernelClock(RCC_KERNEL_CLK48, RCC_KCLK_HSI48) != SPL_OK)
    {
        return USB_PORT_ERR_CLK48_SELECT;
    }

    if (RCC_EnablePeriphClock(RCC_PERIPH_CRS) != SPL_OK)
    {
        return USB_PORT_ERR_CRS_CLOCK;
    }
    /* USB SOF (1 kHz) sync, RELOAD 47999, FELIM 34, automatic trim (RM0440 8.4.6).
     * CRS_Config writes the whole CFGR; it must run with CEN=0, i.e. before CRS_Enable. */
    {
        const CRS_InitTypeDef crs = {
            .sync_source = CRS_SYNCSRC_USB_SOF,
            .sync_divider = 0U,
            .sync_polarity = 0U,
            .reload = CRS_RELOAD_DEFAULT,
            .error_limit = CRS_FELIM_DEFAULT,
            .trim = CRS_TRIM_DEFAULT,
            .auto_trim = 1U,
        };
        if (CRS_Config(&crs) != SPL_OK)
        {
            return USB_PORT_ERR_CRS_CONFIG;
        }
    }
    if (CRS_Enable() != SPL_OK)
    {
        return USB_PORT_ERR_CRS_ENABLE;
    }

    if (RCC_EnablePeriphClock(RCC_PERIPH_USB) != SPL_OK)
    {
        return USB_PORT_ERR_USB_CLOCK;
    }
    return USB_PORT_OK;
}

/* No recovery: errors are only counted and cleared (ERRC clears ERRF/SYNCERR/SYNCMISS/TRIMOVF
 * together). */
void usb_port_poll(void)
{
    CRS_StatusTypeDef st;

    if (CRS_GetStatus(&st) == SPL_ERR_HW)
    {
        s_crs_errors++;
        (void)CRS_ClearFlags(CRS_ICR_ERRC);
    }
}

uint32_t usb_port_crs_error_count(void)
{
    return s_crs_errors;
}

void usb_port_get_uid(uint32_t uid[3])
{
    const volatile uint32_t *p = (const volatile uint32_t *)UID_BASE; /* RM0440 48.1 */

    uid[0] = p[0];
    uid[1] = p[1];
    uid[2] = p[2];
}
