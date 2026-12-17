/* STM32H7 USB port. Description: usb_port.h. Contract: eSPL/H7/Docs/v0.11_USB_CRS_CONTRACT.md.
 *
 * Order: GPIO (PA11 / PA12 AF10, PA9 analog) -> USB supply (PWR_SetUsbSupply EXTERNAL, USB33RDY) -> HSI48 -> USBSEL = HSI48 ->
 * CRS (USB2 SOF, DS12110 trim step) -> OTG bus clock. The OTG registers are driven by the TinyUSB `dwc2` driver. */
#include <stdint.h>
#include "stm32h7xx.h"
#include "stm32h7_status.h"
#include "stm32h7_rcc.h"
#include "stm32h7_gpio.h"
#include "stm32h7_pwr.h"
#include "stm32h7_crs.h"
#include "tusb.h"
#include "usb_port.h"

/* Bounded readiness polls (CCL-2 WDG-11). Time per turn measured on the NUCLEO-H753ZI with the DWT cycle counter (2026-11-25):
 * HSI48 82 core clocks at 64 MHz / 88 at 400 MHz, USB33 60 / 70. Upper bounds: HSI48 128 ms at 64 MHz / 22 ms at 400 MHz,
 * USB33 1.9 s / 0.35 s. Both run in usb_port_init, before the example starts its watchdog. */
#define HSI48_READY_POLLS   100000U
#define USB33_READY_POLLS   2000000U /* USB33RDY rise measured as 9.4 ms on the board (HW-904); bounded loop */
#define USB_AF              10U
#define USB_SOF_HZ          1000UL
#define USB_KERNEL_HZ       48000000UL

static uint32_t s_crs_errors;
static uint32_t s_supply_faults;
static volatile uint32_t s_dwc2_timeouts;  /* written by dcd_dwc2_timeout_cb, possibly in the OTG interrupt */
static volatile uint32_t s_dwc2_last_site;
static volatile uint32_t s_events_dropped; /* TinyUSB events dropped on a full queue (patch 0002) */
static volatile uint32_t s_rx_dropped;     /* OUT bytes that did not fit the stream FIFO (patch 0005), OTG interrupt only */
static volatile uint32_t s_in_timeouts;    /* IN endpoint timeout conditions (patch 0011), OTG interrupt only */
static uint8_t s_supply_ok; /* 1: usb_port_init saw USB33RDY and no loss yet */

/* TinyUSB interrupt: rhport 0 = USB2 OTG (OTG_FS_IRQn, startup: OTG_FS_IRQHandler). */
void OTG_FS_IRQHandler(void)
{
    tud_int_handler(0);
    /* TinyUSB writes flags (GOTGINT etc.); the Cortex-M7 write buffer can retrigger the interrupt even after the interrupt returns: the
     * writes are waited for before returning (CCL-2 KSM-24). */
    __DSB();
}

static uint32_t usb_port_gpio(void)
{
    GPIO_InitTypeDef g;

    /* GPIO_Init checks: the package pin table requires the SYSCFG clock (STATE, observed on the board). */
    if ((RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG) != SPL_OK) || (RCC_EnablePeriphClock(RCC_PERIPH_GPIOA) != SPL_OK))
    {
        return USB_PORT_ERR_GPIO_CLOCK;
    }
    /* PA11 DM, PA12 DP: AF10, high speed (DS12110 AF table). No internal pull: the USB PHY drives its own pull-up. */
    if (GPIO_StructInit(&g) != SPL_OK)
    {
        return USB_PORT_ERR_GPIO_PINS;
    }
    g.pins = (1U << 11) | (1U << 12);
    g.mode = GPIO_MODE_AF;
    g.otype = GPIO_OTYPE_PP;
    g.speed = GPIO_SPEED_VERY_HIGH;
    g.pull = GPIO_PULL_NONE;
    g.alternate = USB_AF;
    if (GPIO_Init(GPIOA, &g) != SPL_OK)
    {
        return USB_PORT_ERR_GPIO_PINS;
    }
    /* PA9 VBUS: additional function (analog), no AF. */
    if (GPIO_StructInit(&g) != SPL_OK)
    {
        return USB_PORT_ERR_GPIO_PINS;
    }
    g.pins = 1U << 9;
    g.mode = GPIO_MODE_ANALOG;
    g.pull = GPIO_PULL_NONE;
    if (GPIO_Init(GPIOA, &g) != SPL_OK)
    {
        return USB_PORT_ERR_GPIO_PINS;
    }
    return USB_PORT_OK;
}

static uint32_t usb_port_supply(void)
{
    uint32_t i;

    if (PWR_SetUsbSupply(PWR_USB_SUPPLY_EXTERNAL) != SPL_OK)
    {
        return USB_PORT_ERR_USB_SUPPLY;
    }
    for (i = 0U; i < USB33_READY_POLLS; i++)
    {
        if (PWR_UsbSupplyReady() == SPL_OK)
        {
            s_supply_ok = 1U;
            return USB_PORT_OK;
        }
    }
    return USB_PORT_ERR_USB33_READY;
}

static uint32_t usb_port_clock(void)
{
    uint32_t ready = 0U;
    uint32_t i;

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
    if (RCC_SetUsbKernelSource(RCC_USBSRC_HSI48) != SPL_OK)
    {
        return USB_PORT_ERR_CLK48_SELECT;
    }
    return USB_PORT_OK;
}

static uint32_t usb_port_crs(void)
{
    CRS_InitTypeDef crs = {0}; /* zeroed: divider 0 (/1) and rising edge need no explicit assignment */
    uint32_t reload = 0U;
    uint32_t felim = 0U;

    if (RCC_EnablePeriphClock(RCC_PERIPH_CRS) != SPL_OK)
    {
        return USB_PORT_ERR_CRS_CLOCK;
    }
    /* 48 MHz target, 1 kHz SOF: RELOAD 47999, FELIM = 42 with the DS12110 trim step (0.175 %). CRS_CFGR selects USB1 SOF at reset: Config
     * is mandatory, source USB2 SOF (CN13 = OTG_HS2). */
    if ((CRS_CalcReload(USB_KERNEL_HZ, USB_SOF_HZ, &reload) != SPL_OK) ||
        (CRS_CalcErrorLimit(USB_KERNEL_HZ, USB_SOF_HZ, CRS_HSI48_STEP_MILLI_PCT, &felim) != SPL_OK))
    {
        return USB_PORT_ERR_CRS_CONFIG;
    }
    crs.sync_source = CRS_SYNCSRC_USB2_SOF;
    crs.reload = reload;
    crs.error_limit = felim;
    crs.trim = CRS_TRIM_DEFAULT;
    crs.auto_trim = 1U;
    if (CRS_Config(&crs) != SPL_OK)
    {
        return USB_PORT_ERR_CRS_CONFIG;
    }
    if (CRS_Enable() != SPL_OK)
    {
        return USB_PORT_ERR_CRS_ENABLE;
    }
    return USB_PORT_OK;
}

uint32_t usb_port_init(void)
{
    uint32_t err = usb_port_gpio();

    if (err == USB_PORT_OK)
    {
        err = usb_port_supply();
    }
    if (err == USB_PORT_OK)
    {
        err = usb_port_clock();
    }
    if (err == USB_PORT_OK)
    {
        err = usb_port_crs();
    }
    if (err == USB_PORT_OK)
    {
        if (RCC_EnablePeriphClock(RCC_PERIPH_USB2OTGFS) != SPL_OK)
        {
            err = USB_PORT_ERR_USB_CLOCK;
        }
    }
    return err;
}

/* No recovery: errors are only counted and cleared (ERRC clears ERRF / SYNCERR / SYNCMISS / TRIMOVF together). Without a USB connection
 * there is no SOF: SYNCMISS is expected to count (HW-908). */
void usb_port_poll(void)
{
    CRS_StatusTypeDef st;
    SPL_Status ps;

    if (CRS_GetStatus(&st) == SPL_ERR_HW)
    {
        s_crs_errors++;
        (void)CRS_ClearFlags(CRS_ICR_ERRC); /* clear result not needed: if the flag stays, it is counted again in the next round */
    }
    /* USB33RDY is monitored at run time (CCL-2 PWR-07): ready going to not ready counts one loss (edge). Deliberate deviation: the
     * port does not switch USB off (the transceiver is not an output stage driving a load, the bus stops by itself when the supply
     * drops); the reaction is the application's decision via usb_port_supply_fault_count() (H7 Docs/v0.11_USB_TEST_PLAN.md section 9). */
    ps = PWR_UsbSupplyReady();
    if (ps == SPL_OK)
    {
        s_supply_ok = 1U;
    }
    else if ((ps == SPL_BUSY) && (s_supply_ok != 0U))
    {
        s_supply_ok = 0U;
        s_supply_faults++;
    }
    else
    {
        /* detector off (STATE) or loss already counted */
    }
}

/* Hook of the TinyUSB dwc2 bounded waits (eSPL patch 0001); overrides the weak default of dwc2_common.c. */
void dcd_dwc2_timeout_cb(uint8_t site);
void dcd_dwc2_timeout_cb(uint8_t site)
{
    /* Called from the OTG interrupt and from the main loop (tud_task -> endpoint stall -> FIFO flush): the counter update is a
     * short critical section (CCL-2 KSM-05 / KSM-21); interrupts are re-enabled only if they were enabled on entry. */
    const uint32_t pm = __get_PRIMASK();

    __disable_irq();
    s_dwc2_timeouts++;
    s_dwc2_last_site = site;
    if (pm == 0U)
    {
        __enable_irq(); /* interrupts were enabled on entry */
    }
}

/* Hook of the TinyUSB event queue (eSPL patch 0002): an event dropped because the queue was full (CCL-2 KSM-17). Runs in the
 * OTG interrupt (and in thread context for deferred events): same critical section. */
void tud_event_dropped_cb(uint8_t rhport, uint32_t eventid, bool in_isr)
{
    const uint32_t pm = __get_PRIMASK();

    (void)rhport;
    (void)eventid;
    (void)in_isr;
    __disable_irq();
    s_events_dropped++;
    if (pm == 0U)
    {
        __enable_irq(); /* interrupts were enabled on entry */
    }
}

/* Hooks of TinyUSB patches 0005 (OUT bytes dropped on a full stream FIFO, CCL-2 KSM-17) and 0011 (IN endpoint timeout condition,
 * CCL-2 KSM-13). Both are called only from the OTG interrupt (the only writer), the main loop only reads: no critical section;
 * saturating (CCL-2 CC-07). */
static void sat_add(volatile uint32_t *c, uint32_t n)
{
    const uint32_t old = *c;
    const uint32_t sum = old + n; /* unsigned: wraps on overflow */

    *c = (sum < old) ? 0xFFFFFFFFU : sum;
}

void dcd_dwc2_rx_drop_cb(uint8_t epnum, uint16_t bytes);
void dcd_dwc2_rx_drop_cb(uint8_t epnum, uint16_t bytes)
{
    (void)epnum;
    sat_add(&s_rx_dropped, (uint32_t)bytes);
}

void dcd_dwc2_in_timeout_cb(uint8_t epnum);
void dcd_dwc2_in_timeout_cb(uint8_t epnum)
{
    (void)epnum;
    sat_add(&s_in_timeouts, 1U);
}

uint32_t usb_port_rx_drop_bytes(void)
{
    return s_rx_dropped;
}

uint32_t usb_port_in_timeout_count(void)
{
    return s_in_timeouts;
}

uint32_t usb_port_event_drop_count(void)
{
    return s_events_dropped;
}

uint32_t usb_port_dwc2_timeout_count(void)
{
    return s_dwc2_timeouts;
}

uint32_t usb_port_dwc2_last_timeout_site(void)
{
    return s_dwc2_last_site;
}

uint32_t usb_port_supply_fault_count(void)
{
    return s_supply_faults;
}

uint32_t usb_port_crs_error_count(void)
{
    return s_crs_errors;
}

void usb_port_get_uid(uint32_t uid[3])
{
    const volatile uint32_t *p = (const volatile uint32_t *)UID_BASE; /* RM0433 Section 61 (UID) */

    uid[0] = p[0];
    uid[1] = p[1];
    uid[2] = p[2];
}
