/* G431_TinyUsbVendor - STM32G4 SPL + TinyUSB 0.21.0 example (NUCLEO-G431RB).
 *
 * Purpose: build an MCAN-like USB structure (EP0 + bulk OUT/IN 64 B, vendor class, WinUSB)
 * on G4, measure the flash/RAM cost and verify it on the board.
 * Application: every byte received on bulk OUT is sent back on bulk IN (loopback).
 *
 * Layers:
 *   board (this file)     SYSCLK, LED, main loop, application logic
 *   USB/port/stm32g4      HSI48 + CRS, USB clock, pins, interrupts, UID
 *   USB/common            vendor + WinUSB descriptors
 *   ThirdParty/tinyusb    USB stack
 *
 * Clock: SYSCLK 170 MHz = HSI16 / 4 * 85 / 2 (independent of HSE; USB uses HSI48).
 * Pins: USB_DM PA11, USB_DP PA12 (NUCLEO has no user USB socket: separate cable,
 *   NO external pull-up, the DP pull-up is on chip - BCDR.DPPU, TinyUSB dcd_connect).
 * LED (PA5): not connected 4 Hz, enumerated 1 Hz, suspend off,
 *   init failure = steady on + step number in the fault_stage variable.
 *
 * Error policy: if an init step fails, execution does not continue and no recovery is tried;
 * fault_stage shows which step failed (read with the debugger):
 *   1..11 clock (this file), 20..21 LED, 30..38 USB port (usb_port.h), 40 tusb_init. */
#include <stdint.h>
#include "stm32g4xx.h"
#include "stm32g4_status.h"
#include "stm32g4_rcc.h"
#include "stm32g4_gpio.h"
#include "stm32g4_pwr.h"
#include "stm32g4_flash.h"
#include "tusb.h"
#include "usb_port.h"
#include "usb_vendor_winusb.h"

#define SYSCLK_HZ 170000000UL

#define LED_PORT GPIOA
#define LED_PIN  5U

/* ---- Visible state (watched with the debugger) ---- */
typedef struct
{
    uint32_t rx_bytes;       /* read from bulk OUT */
    uint32_t tx_bytes;       /* written to bulk IN */
    uint32_t tx_short;       /* write() accepted less than requested (should not happen) */
    uint32_t mount_count;
    uint32_t umount_count;
    uint32_t suspend_count;
} usb_stats_t;

volatile usb_stats_t g_usb_stats;
volatile uint32_t fault_stage; /* 0 = no error */

static volatile uint32_t s_ms;
static uint32_t s_blink_ms = 125U;

void SysTick_Handler(void)
{
    s_ms++;
}

/* TinyUSB time source with OPT_OS_NONE (osal_none.h). */
uint32_t tusb_time_millis_api(void)
{
    return s_ms;
}

static void fault(uint32_t stage)
{
    fault_stage = stage;
    (void)GPIO_Write(LED_PORT, (uint16_t)(1U << LED_PIN), 1U);
    for (;;)
    {
        __NOP();
    }
}

static void check(SPL_Status st, uint32_t stage)
{
    if (st != SPL_OK)
    {
        fault(stage);
    }
}

/* Bounded wait: at most 'limit' rounds until ready(...) is 1. */
static void wait_flag(SPL_Status (*get)(uint8_t *), uint32_t limit, uint32_t stage)
{
    uint8_t ready = 0U;

    for (uint32_t i = 0U; i < limit; i++)
    {
        if ((get(&ready) == SPL_OK) && (ready != 0U))
        {
            return;
        }
    }
    fault(stage);
}

static void wait_sysclk_pll(void)
{
    RCC_SysclkTypeDef src = RCC_SYSCLK_HSI16;

    for (uint32_t i = 0U; i < 100000U; i++)
    {
        if ((RCC_GetSysclkSource(&src) == SPL_OK) && (src == RCC_SYSCLK_PLL))
        {
            return;
        }
    }
    fault(9U);
}

/* Sequence of Docs/v0.11_RCC_CONTRACT.md section 3 (same as HwTest T01), source HSI16. */
static void clock_init(void)
{
    RCC_PllConfigTypeDef pll;
    uint32_t ws = 0U;

    check(RCC_EnablePeriphClock(RCC_PERIPH_PWR), 1U);
    check(RCC_SetAhbPrescaler(2U), 2U);
    check(PWR_StartVoltageScaling(PWR_RANGE1_BOOST), 3U);
    wait_flag(PWR_GetVoltageScalingStatus, 100000U, 4U);
    check(FLASH_CalcLatency(SYSCLK_HZ, FLASH_RANGE1_BOOST, &ws), 5U);
    check(FLASH_SetLatency(ws), 5U);
    check(FLASH_ConfigAccelerator(1U, 1U, 1U), 5U);

    pll.source = RCC_PLLSRC_HSI16;
    pll.m = 4U;  /* 16 / 4 = 4 MHz VCO input */
    pll.n = 85U; /* 340 MHz VCO */
    pll.p = 2U;
    pll.q = 2U;
    pll.r = 2U;  /* 170 MHz */
    pll.p_enable = 0U;
    pll.q_enable = 0U;
    pll.r_enable = 1U;
    pll.reserved = 0U;
    check(RCC_ConfigPll(&pll, 0U), 6U);
    check(RCC_EnablePll(), 7U);
    wait_flag(RCC_GetPllReady, 100000U, 8U);
    check(RCC_SetSysclkSource(RCC_SYSCLK_PLL), 9U);
    wait_sysclk_pll();

    /* Stay at HCLK = 85 MHz for >= 1 us, then /1 (RM0440 7.2.7). */
    for (volatile uint32_t i = 0U; i < 200U; i++)
    {
    }
    check(RCC_SetAhbPrescaler(1U), 10U);
    check(RCC_SetApbPrescalers(1U, 1U), 10U);

    SystemCoreClock = SYSCLK_HZ;
    if (SysTick_Config(SYSCLK_HZ / 1000U) != 0U)
    {
        fault(11U);
    }
}

static void led_init(void)
{
    GPIO_InitTypeDef g;

    check(RCC_GpioClockEnable(LED_PORT), 20U);
    GPIO_StructInit(&g);
    g.pins = 1U << LED_PIN;
    g.mode = GPIO_MODE_OUTPUT;
    g.output_type = GPIO_OUTPUT_PUSH_PULL;
    g.speed = GPIO_SPEED_LOW;
    g.pull = GPIO_NO_PULL;
    g.initial_level = 0U;
    check(GPIO_Init(LED_PORT, &g), 21U);
}

/* ---- TinyUSB callbacks ---- */
void tud_mount_cb(void)
{
    g_usb_stats.mount_count++;
    s_blink_ms = 500U;
}

void tud_umount_cb(void)
{
    g_usb_stats.umount_count++;
    s_blink_ms = 125U;
}

void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    g_usb_stats.suspend_count++;
    s_blink_ms = 0U;
}

void tud_resume_cb(void)
{
    s_blink_ms = tud_mounted() ? 500U : 125U;
}

/* WinUSB (MS OS 2.0) first; this example has no vendor request of its own: the rest is STALL. */
bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, const tusb_control_request_t *request)
{
    return usb_winusb_control_xfer(rhport, stage, request);
}

/* Loopback: read only as much as there is room on the IN side, so no byte is dropped. */
static void loopback_task(void)
{
    uint8_t buf[64];
    uint32_t room;
    uint32_t n;
    uint32_t w;

    if (!tud_vendor_mounted())
    {
        return;
    }
    room = tud_vendor_write_available();
    if (room == 0U)
    {
        return;
    }
    if (room > sizeof(buf))
    {
        room = sizeof(buf);
    }
    n = tud_vendor_read(buf, room);
    if (n == 0U)
    {
        return;
    }
    g_usb_stats.rx_bytes += n;
    w = tud_vendor_write(buf, n);
    g_usb_stats.tx_bytes += w;
    if (w != n)
    {
        g_usb_stats.tx_short++;
    }
    (void)tud_vendor_write_flush();
}

static void led_task(void)
{
    static uint32_t last;
    static uint8_t on;

    if (s_blink_ms == 0U)
    {
        (void)GPIO_Write(LED_PORT, (uint16_t)(1U << LED_PIN), 0U);
        return;
    }
    if ((s_ms - last) >= s_blink_ms)
    {
        last = s_ms;
        on ^= 1U;
        (void)GPIO_Write(LED_PORT, (uint16_t)(1U << LED_PIN), on);
    }
}

int main(void)
{
    const tusb_rhport_init_t dev_init = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL};
    uint32_t err;

    clock_init();
    led_init();
    err = usb_port_init();
    if (err != USB_PORT_OK)
    {
        fault(err);
    }
    if (!tusb_init(0, &dev_init))
    {
        fault(40U);
    }

    for (;;)
    {
        tud_task();
        loopback_task();
        usb_port_poll();
        led_task();
    }
}
