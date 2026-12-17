/* SPDX-License-Identifier: MIT */
/* LPTIM_PwmLse: LPTIM1 clocked by the 32.768 kHz LSE crystal outputs a 1024 Hz PWM on PB2
 * (LPTIM1_OUT, AF1); the duty cycle cycles 25 % -> 50 % -> 75 % every 2 s.
 *   Kernel clock LSE 32768 Hz, PRESC /1, ARR 31 -> period 32 counts = 1024 Hz.
 *   PWM (WAVE = 0, WAVPOL = 0): the output goes high after the CMP match and low after the ARR
 *   match. ERRATA ES0431 2.9.3: both events come one kernel clock late, so the output rises at
 *   CNT = CMP + 1 and falls at CNT = 0: high for ARR - CMP counts. The driver duty "program
 *   CMP = wanted - 1" means: for a rising edge at count 24 (8 high counts of 32 = 25 %) write
 *   CMP 23; CMP 23 / 15 / 7 -> 25 / 50 / 75 %. 0 % and 100 % cannot be produced.
 * The LSE clock keeps LPTIM1 running in Stop mode too (not shown here; see LPTIM_StopWakeup).
 * Shows: the LSE start needs backup-domain access (PWR clock + DBP, RCC_BDCR); kernel clock
 * selection (RCC_SetKernelClock LPTIM1 = LSE) after the LSE is ready and BEFORE the LPTIM1 bus
 * clock / enable; the polling sequence of the driver header: LPTIM_Init (ENABLE = 0) ->
 * LPTIM_Enable -> ARR, then CMP, each acknowledged through LPTIM_SyncStatus (ARROK / CMPOK come
 * from the slow kernel clock domain: every poll is bounded) -> LPTIM_Start. ARR is written
 * before CMP because CMP must stay below ARR (LPTIM_SetCompare PARAM). preload = 1: a new CMP
 * takes effect at the end of the running period (no glitch). No LPTIM interrupt is enabled, so
 * ARR / CMP may be written while running (ES0431 2.9.2 forbids it only with IER != 0).
 * B1 (PC13) is not used: toggling PC13 disturbs the LSE crystal (ES0431 2.2.8). */
#include "ex_board.h"

#define LSE_DRIVE 0U         /* LSEDRV lowest; the G431 board test (T11) starts X2 with it */
#define LSE_TIMEOUT_MS 3000U /* crystal start-up can take ~2 s */
#define PWM_ARR 31U
#define SYNC_TIMEOUT_MS 10U /* an ARR / CMP write is acknowledged within a few LSE cycles */
#define LPTIM1_OUT_AF 1U    /* PB2 = LPTIM1_OUT (DS12589 / DS12288 AF table) */

static LPTIM_SyncTypeDef g_sync; /* caller-owned write tracking, zero-initialised */

static void LseStart(void)
{
    uint8_t ready = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR));
    EX_CHECK(PWR_SetBackupAccess(1U));         /* LSE control is in RCC_BDCR (backup domain) */
    EX_WAIT(RTC_LSEStart(LSE_DRIVE, 0U), 10U); /* BUSY: LSERDY still falling after LSEON = 0 */
    EX_WAIT_FLAG(RTC_LSEReady(&ready), ready, LSE_TIMEOUT_MS);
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
    Ex_Print("\r\nLPTIM_PwmLse: LPTIM1 PWM on PB2 from the LSE\r\n");
    LseStart();

    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_LPTIM1, RCC_KCLK_LSE)); /* LPTIM1 still disabled */
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_LPTIM1));
    EX_CHECK(RCC_GetKernelClock(RCC_KERNEL_LPTIM1, EX_HSE_HZ, &kernel_hz));
    Ex_Print("kernel clock ");
    Ex_PrintU32(kernel_hz);
    Ex_Print(" Hz, PWM ");
    Ex_PrintU32(kernel_hz / (PWM_ARR + 1U));
    Ex_Print(" Hz\r\n");

    EX_CHECK(RCC_GpioClockEnable(GPIOB));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 2U; /* PB2 = LPTIM1_OUT */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.alternate = LPTIM1_OUT_AF;
    EX_CHECK(GPIO_Init(GPIOB, &pin));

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
    /* SyncStatus OK also proves the two-kernel-clock enable latency has passed (header). */
    EX_CHECK(LPTIM_Start(LPTIM1, LPTIM_START_CONTINUOUS));

    for (;;)
    {
        Ex_Print("duty ");
        Ex_Print(duty_text[step]);
        Ex_Print(" % (CMP ");
        Ex_PrintU32(cmp_values[step]);
        Ex_Print(")\r\n");
        Ex_LedToggle();
        Ex_DelayMs(2000U);
        step = (step + 1U) % 3U;
        SetCompare(cmp_values[step]);
    }
}
