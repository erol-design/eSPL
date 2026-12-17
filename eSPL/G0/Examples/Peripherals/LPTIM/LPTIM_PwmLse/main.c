/* SPDX-License-Identifier: MIT */
/* LPTIM_PwmLse: LPTIM1 clocked by the 32.768 kHz LSE crystal outputs a 1024 Hz PWM on PA0
 * (LPTIM1_OUT, AF5); the duty cycle cycles 25 % -> 50 % -> 75 % every 2 s.
 *   Kernel clock LSE 32768 Hz, PRESC /1, ARR 31 -> period 32 counts = 1024 Hz.
 *   PWM (WAVE = 0, WAVPOL = 0): output set when CNT exceeds CMP, reset at CNT = ARR (RM0444
 *   26.4.10): high for ARR - CMP counts, so CMP 23 / 15 / 7 -> 25 / 50 / 75 %.
 * The LSE clock keeps LPTIM1 running in Stop mode too (not shown here; see LPTIM_StopWakeup).
 * Shows: kernel clock selection (RCC_SetKernelClock LPTIM1 = LSE) after the LSE is ready, LSE
 * start needs backup-domain access (PWR clock + DBP); the LPTIM sequence Init (ENABLE = 0) ->
 * Enable -> ARR / CMP writes, each acknowledged through LPTIM_SyncStatus (ARROK / CMPOK come from
 * the slow kernel clock domain: the poll is bounded) -> Start; preload = 1, so a new CMP takes
 * effect at the end of the running period. LPTIM is missing on the value line
 * (SPL_G0_HAS_LPTIM). */
#include "ex_board.h"

#if SPL_G0_HAS_LPTIM

#define LSE_DRIVE 1U /* LSEDRV medium-low, as Basic/ex_rtc.c */
#define PWM_ARR 31U
#define SYNC_TIMEOUT_MS 10U /* an ARR / CMP write is acknowledged within a few LSE cycles */

static LPTIM_SyncTypeDef g_sync; /* caller-owned write tracking, zero-initialised */

static void LseStart(void)
{
    uint8_t ready = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR));
    EX_CHECK(PWR_SetBackupAccess(1U));         /* LSE control is in RCC_BDCR (backup domain) */
    EX_WAIT(RTC_LSEStart(LSE_DRIVE, 0U), 10U); /* BUSY: LSERDY still falling after LSEON = 0 */
    EX_WAIT_FLAG(RTC_LSEReady(&ready), ready, 3000U); /* crystal start-up can take ~2 s */
}

static void SetCompare(uint32_t cmp)
{
    EX_WAIT(LPTIM_SetCompare(LPTIM1, &g_sync, cmp), SYNC_TIMEOUT_MS);
    EX_WAIT(LPTIM_SyncStatus(LPTIM1, &g_sync), SYNC_TIMEOUT_MS);
}

int main(void)
{
    static const uint32_t cmp_values[3] = {23U, 15U, 7U};
    static const char *const duty_text[3] = {"25", "50", "75"};
    GPIO_InitTypeDef pin;
    LPTIM_InitTypeDef init;
    uint32_t kernel_hz = 0U;
    uint32_t step = 0U;

    Ex_Init();
    Ex_Print("\r\nLPTIM_PwmLse: LPTIM1 PWM on PA0 from the LSE\r\n");
    LseStart();

    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_LPTIM1, RCC_KSRC_LSE)); /* LPTIM1 still disabled */
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_LPTIM1));
    EX_CHECK(RCC_GetKernelClock(RCC_KERNEL_LPTIM1, 0U, &kernel_hz));
    Ex_Print("kernel clock ");
    Ex_PrintU32(kernel_hz);
    Ex_Print(" Hz, PWM ");
    Ex_PrintU32(kernel_hz / (PWM_ARR + 1U));
    Ex_Print(" Hz\r\n");

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 0U; /* PA0 = LPTIM1_OUT */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.alternate = 5U;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    init.clock_source = LPTIM_CLOCK_INTERNAL; /* counts the kernel clock (LSE) */
    init.clock_polarity = LPTIM_CKPOL_RISING;
    init.clock_filter = 0U;
    init.trigger_filter = 0U;
    init.prescaler = 0U; /* /1 */
    init.trigger_source = 0U;
    init.trigger_edge = LPTIM_TRIGGER_SOFTWARE;
    init.timeout = 0U;
    init.set_once = 0U; /* PWM */
    init.polarity = 0U;
    init.preload = 1U; /* ARR / CMP update at the end of the period: no glitch */
    init.count_external = 0U;
    init.encoder = 0U;
    EX_CHECK(LPTIM_Init(LPTIM1, &init));
    EX_CHECK(LPTIM_Enable(LPTIM1));
    EX_WAIT(LPTIM_SetAutoReload(LPTIM1, &g_sync, PWM_ARR), SYNC_TIMEOUT_MS);
    EX_WAIT(LPTIM_SyncStatus(LPTIM1, &g_sync), SYNC_TIMEOUT_MS);
    SetCompare(cmp_values[0]);
    EX_CHECK(LPTIM_Start(LPTIM1, LPTIM_START_CONTINUOUS));

    for (;;)
    {
        Ex_Print("duty ");
        Ex_Print(duty_text[step]);
        Ex_Print(" %\r\n");
        Ex_LedToggle();
        Ex_DelayMs(2000U);
        step = (step + 1U) % 3U;
        SetCompare(cmp_values[step]);
    }
}

#else /* no LPTIM on this SKU */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nLPTIM_PwmLse: needs a SKU with LPTIM\r\n");
    for (;;)
    {
    }
}

#endif
