/* Nuvoton M460 USB port. Description: usb_port.h
 *
 * Order of the PHY steps from the vendor sample HSUSBD_VCOM_SerialEmulator (SYS_Init): role device, HSUSBEN, wait at
 * least 10 us, HSUSBACT, then the HSUSBD clock. SYS_USBPHY and SYS_IPRST0 are write protected (TRM 6.2). */
#include <stdint.h>
#include "NuMicro.h"
#include "tusb.h"
#include "usb_port.h"

/* PHY enable to active delay: vendor waits > 10 us. Each turn of the volatile loop takes at least 2 CPU cycles, so
 * SystemCoreClock / 100000 turns are >= 20 us at any HCLK. ERR_CL_M46X_204: SystemCoreClock is a variable; when the
 * clock was raised without SystemCoreClockUpdate it still says 12 MHz (__HXT) and the wait was 1.2 us at 200 MHz. The
 * loop runs at least USB_PORT_PHY_MIN_TURNS turns: 20 us at the M460 maximum HCLK of 200 MHz. */
#define USB_PORT_PHY_DELAY_DIV 100000UL
#define USB_PORT_PHY_MIN_TURNS 2000UL

/* TinyUSB interrupt: the HSUSBD has one line. */
void USBD20_IRQHandler(void)
{
    tud_int_handler(0);
}

static void usb_port_relock(uint32_t was_locked)
{
    if (was_locked != 0U)
    {
        SYS_LockReg();
    }
}

/* registers unlocked by the caller: HSUSBROLE 00 = standard device, HSUSBEN = 1, HSUSBACT = 0; then HSUSBACT after the
 * delay; read back */
static uint32_t usb_port_phy_on(void)
{
    uint32_t v;
    volatile uint32_t i;
    uint32_t turns = SystemCoreClock / USB_PORT_PHY_DELAY_DIV;

    if (turns < USB_PORT_PHY_MIN_TURNS)
    {
        turns = USB_PORT_PHY_MIN_TURNS;
    }
    SYS->USBPHY = (SYS->USBPHY & ~(SYS_USBPHY_HSUSBROLE_Msk | SYS_USBPHY_HSUSBACT_Msk)) | SYS_USBPHY_HSUSBEN_Msk;
    for (i = 0U; i < turns; i++)
    {
    }
    SYS->USBPHY |= SYS_USBPHY_HSUSBACT_Msk;
    v = SYS->USBPHY;
    if (((v & SYS_USBPHY_HSUSBROLE_Msk) != 0U) || ((v & SYS_USBPHY_HSUSBEN_Msk) == 0U) ||
        ((v & SYS_USBPHY_HSUSBACT_Msk) == 0U))
    {
        return USB_PORT_ERR_PHY_ROLE;
    }
    return USB_PORT_OK;
}

uint32_t usb_port_init(void)
{
    uint32_t was_locked;

    if ((CLK->STATUS & CLK_STATUS_HXTSTB_Msk) == 0U)
    {
        return USB_PORT_ERR_HXT_READY;
    }
    was_locked = SYS_IsRegLocked();
    if ((was_locked != 0U) && (SYS_UnlockReg() != SYS_UNLOCK_OK))
    {
        return USB_PORT_ERR_UNLOCK;
    }
    if (usb_port_phy_on() != USB_PORT_OK)
    {
        usb_port_relock(was_locked);
        return USB_PORT_ERR_PHY_ROLE;
    }

    CLK_EnableModuleClock(HSUSBD_MODULE);
    if ((CLK->AHBCLK0 & CLK_AHBCLK0_HSUSBDCKEN_Msk) == 0U)
    {
        usb_port_relock(was_locked);
        return USB_PORT_ERR_USB_CLOCK;
    }
    SYS_ResetModule(HSUSBD_RST);
    usb_port_relock(was_locked);
    return USB_PORT_OK;
}

/* The register lock is global (SYS_REGLCTL): an interrupt that calls SYS_LockReg between the unlock and the reset write
 * makes the protected IPRST write a no-op without an error. The callers mask only the USB interrupt (U-13); an
 * application that locks the registers in an interrupt must not do so while USB is (re)started (ERR_CL_M46X_205). */
uint32_t usb_port_controller_reset(void)
{
    uint32_t was_locked = SYS_IsRegLocked();

    if ((was_locked != 0U) && (SYS_UnlockReg() != SYS_UNLOCK_OK))
    {
        return USB_PORT_ERR_UNLOCK;
    }
    SYS_ResetModule(HSUSBD_RST);
    usb_port_relock(was_locked);
    return USB_PORT_OK;
}

void usb_port_poll(void)
{
}

uint32_t usb_port_crs_error_count(void)
{
    return 0U;
}

/* FMC READ_UID needs the ISP clock and ISPEN (write protected); both are restored. On an unlock failure the ID words
 * stay 0xFFFFFFFF; FMC_ReadUID (BSP fmc.h) waits at most FMC_TIMEOUT_READ and also returns 0xFFFFFFFF on a time-out. The
 * register lock note of usb_port_controller_reset applies here too. */
void usb_port_get_uid(uint32_t uid[3])
{
    uint32_t was_locked = SYS_IsRegLocked();
    uint32_t ispctl;
    uint32_t clk;
    uint32_t k;

    uid[0] = 0xFFFFFFFFUL;
    uid[1] = 0xFFFFFFFFUL;
    uid[2] = 0xFFFFFFFFUL;
    if ((was_locked != 0U) && (SYS_UnlockReg() != SYS_UNLOCK_OK))
    {
        return;
    }
    clk = CLK->AHBCLK0 & CLK_AHBCLK0_ISPCKEN_Msk;
    CLK->AHBCLK0 |= CLK_AHBCLK0_ISPCKEN_Msk;
    ispctl = FMC->ISPCTL & FMC_ISPCTL_ISPEN_Msk;
    FMC_ENABLE_ISP();
    for (k = 0U; k < 3U; k++)
    {
        uid[k] = FMC_ReadUID((uint8_t)k);
    }
    if (ispctl == 0U)
    {
        FMC_DISABLE_ISP();
    }
    if (clk == 0U)
    {
        CLK->AHBCLK0 &= ~CLK_AHBCLK0_ISPCKEN_Msk;
    }
    usb_port_relock(was_locked);
}
