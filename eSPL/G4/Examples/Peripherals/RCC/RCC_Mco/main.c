/* SPDX-License-Identifier: MIT */
/* RCC_Mco: the microcontroller clock output MCO on PA8 shows seven clock sources in turn, each
 * for 4 s, with a divider that keeps the pin at or below 24 MHz:
 *
 *   SYSCLK (HSI16)  16 MHz      / 4  -> 4 MHz
 *   HSI16           16 MHz      / 2  -> 8 MHz
 *   HSE             24 MHz      / 4  -> 6 MHz      (crystal X3)
 *   PLL (PLLRCLK)   80 MHz      / 16 -> 5 MHz      (HSI16 / M 4 x N 40 / R 2)
 *   LSI             32 kHz      / 1  -> ~32 kHz    (+-5 %, uncalibrated)
 *   LSE             32.768 kHz  / 1  -> 32.768 kHz (crystal X2)
 *   HSI48           48 MHz      / 2  -> 24 MHz
 *
 * A frequency counter or scope on PA8 checks each oscillator; the console prints the source and
 * the expected frequency. The oscillators that are only started for the MCO (HSE, PLL, LSI,
 * HSI48) are stopped again once the MCO has moved on.
 *
 * Shows: caller duties of RCC_ConfigMco (source oscillator running, PA8 alternate function AF0
 * through the GPIO driver, very high speed for the 24 MHz step) and of RCC_StopOsc /
 * RCC_DisablePll ("MCO users are not checked: stop them first"): the MCO is switched to the next
 * source before its old source is stopped. A source or divider switch while MCO runs may
 * shorten or stretch one output period: a circuit clocked from MCO must tolerate that, or MCO is
 * configured once.
 * LSE needs backup-domain write access (PWR clock, PWR_SetBackupAccess) and is left running at
 * the end: it has no stop API outside a backup-domain reset, which would also erase the RTC.
 * Its drive level is the same in every example of the series (RTC_LSEStart refuses another one
 * while the LSE runs). The button is not used: PC13 stays static while the LSE runs (ES0431
 * 2.2.8). */
#include "ex_board.h"

#define MCO_PORT GPIOA
#define MCO_PIN 8U
#define MCO_AF 0U
#define LSE_DRIVE 0U /* LSEDRV low; same value in all examples of the series */
#define STEP_MS 4000U
#define POLL_MS 10U

typedef enum
{
    PRIV_NONE = 0,
    PRIV_HSE,
    PRIV_PLL,
    PRIV_LSI,
    PRIV_HSI48
} PrivateOsc;

typedef struct
{
    RCC_McoSourceTypeDef source;
    uint32_t divider;
    PrivateOsc private_osc; /* oscillator started for this step only */
    const char *text;
} McoStep;

static void StartOsc(RCC_OscTypeDef osc, uint32_t timeout_ms)
{
    uint8_t ready = 0U;

    EX_CHECK(RCC_StartOsc(osc));
    EX_WAIT_FLAG(RCC_GetOscReady(osc, &ready), ready, timeout_ms);
}

static void StartPll80(void)
{
    RCC_PllConfigTypeDef pll;
    uint8_t ready = 0U;

    pll.source = (uint32_t)RCC_PLLSRC_HSI16;
    pll.m = 4U;  /* 4 MHz VCO input */
    pll.n = 40U; /* 160 MHz VCO */
    pll.p = 2U;
    pll.q = 2U;
    pll.r = 2U; /* 80 MHz: inside the Range 1 normal limit (150 MHz) of the reset state */
    pll.p_enable = 0U;
    pll.q_enable = 0U;
    pll.r_enable = 1U;
    pll.reserved = 0U;
    EX_CHECK(RCC_ConfigPll(&pll, 0U));
    EX_CHECK(RCC_EnablePll());
    EX_WAIT_FLAG(RCC_GetPllReady(&ready), ready, POLL_MS);
}

/* PLL off and confirmed off (GetPllReady: STATE once PLLON = 0 and PLLRDY = 0), so that the next
 * RCC_ConfigPll is accepted. */
static void StopPll(void)
{
    SPL_Status st;
    uint8_t ready = 1U;
    uint32_t t0;

    EX_CHECK(RCC_DisablePll());
    t0 = Ex_Millis();
    st = RCC_GetPllReady(&ready);
    while ((st == SPL_OK) && (ready != 0U))
    {
        if (Ex_Expired(t0, POLL_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        st = RCC_GetPllReady(&ready);
    }
    if (st != SPL_ERR_STATE)
    {
        Ex_Fatal(st, (uint32_t)__LINE__);
    }
}

static void StartPrivate(PrivateOsc osc)
{
    switch (osc)
    {
    case PRIV_HSE:
        EX_WAIT(RCC_SetHseBypass(0U), POLL_MS); /* crystal X3 */
        StartOsc(RCC_OSC_HSE, 200U);
        break;
    case PRIV_PLL:
        StartPll80();
        break;
    case PRIV_LSI:
        StartOsc(RCC_OSC_LSI, POLL_MS);
        break;
    case PRIV_HSI48:
        StartOsc(RCC_OSC_HSI48, POLL_MS);
        break;
    default:
        break;
    }
}

/* Called only after the MCO no longer uses the oscillator (RCC_StopOsc does not check MCO). */
static void StopPrivate(PrivateOsc osc)
{
    switch (osc)
    {
    case PRIV_HSE:
        EX_CHECK(RCC_StopOsc(RCC_OSC_HSE));
        break;
    case PRIV_PLL:
        StopPll();
        break;
    case PRIV_LSI:
        EX_CHECK(RCC_StopOsc(RCC_OSC_LSI));
        break;
    case PRIV_HSI48:
        EX_CHECK(RCC_StopOsc(RCC_OSC_HSI48));
        break;
    default:
        break;
    }
}

static void LseStart(void)
{
    uint8_t ready = 0U;

    /* RCC_BDCR is in the backup domain: writable only with DBP = 1. */
    EX_CHECK(PWR_SetBackupAccess(1U));
    EX_WAIT(RTC_LSEStart(LSE_DRIVE, 0U), POLL_MS);    /* BUSY: LSERDY still falling */
    EX_WAIT_FLAG(RTC_LSEReady(&ready), ready, 5000U); /* crystal start-up up to ~2 s */
}

static void McoPin(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(MCO_PORT));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << MCO_PIN;
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_VERY_HIGH; /* clean edges up to 24 MHz */
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.alternate = MCO_AF;
    pin.initial_level = 0U;
    EX_CHECK(GPIO_Init(MCO_PORT, &pin));
}

int main(void)
{
    static const McoStep steps[] = {
        {RCC_MCO_SYSCLK, 4U, PRIV_NONE, "SYSCLK (HSI16) / 4  = 4 MHz"},
        {RCC_MCO_HSI16, 2U, PRIV_NONE, "HSI16 / 2           = 8 MHz"},
        {RCC_MCO_HSE, 4U, PRIV_HSE, "HSE / 4             = 6 MHz"},
        {RCC_MCO_PLL, 16U, PRIV_PLL, "PLLRCLK 80 MHz / 16 = 5 MHz"},
        {RCC_MCO_LSI, 1U, PRIV_LSI, "LSI / 1             = ~32 kHz"},
        {RCC_MCO_LSE, 1U, PRIV_NONE, "LSE / 1             = 32768 Hz"},
        {RCC_MCO_HSI48, 2U, PRIV_HSI48, "HSI48 / 2           = 24 MHz"},
    };
    uint32_t n = sizeof(steps) / sizeof(steps[0]);
    uint32_t i;
    PrivateOsc previous = PRIV_NONE;

    Ex_Init();
    Ex_Print("\r\nRCC_Mco: clock sources on PA8 (MCO), 4 s each\r\n");

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR)); /* PWR driver caller duty */
    LseStart();
    EX_CHECK(RCC_ConfigMco(RCC_MCO_OFF, 1U)); /* defined state before the pin is driven */
    McoPin();

    for (;;)
    {
        for (i = 0U; i < n; i++)
        {
            StartPrivate(steps[i].private_osc);
            EX_CHECK(RCC_ConfigMco(steps[i].source, steps[i].divider));
            StopPrivate(previous); /* the MCO has left it */
            previous = steps[i].private_osc;
            Ex_Print("MCO = ");
            Ex_Print(steps[i].text);
            Ex_Print("\r\n");
            Ex_LedToggle();
            Ex_DelayMs(STEP_MS);
        }
        EX_CHECK(RCC_ConfigMco(RCC_MCO_OFF, 1U));
        StopPrivate(previous);
        previous = PRIV_NONE;
        Ex_Print("MCO off for 4 s\r\n\r\n");
        Ex_DelayMs(STEP_MS);
    }
}
