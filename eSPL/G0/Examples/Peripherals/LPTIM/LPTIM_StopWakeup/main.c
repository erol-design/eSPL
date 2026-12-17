/* SPDX-License-Identifier: MIT */
/* LPTIM_StopWakeup: the MCU sleeps in Stop 1 mode; LPTIM1, clocked by the LSI (keeps running in
 * Stop), raises its autoreload-match interrupt about once per second and wakes it up. After each
 * wake-up the LED toggles and a counter is printed, then the MCU stops again.
 *   Kernel clock LSI ~32 kHz, PRESC /32 -> ~1 kHz, ARR 999 -> ~1 s (LSI tolerance applies).
 * Order forced by the driver (ES0548 2.9.2 and RM0444 26.7.3): ARR is written only with
 * ENABLE = 1 and IER = 0, IER only with ENABLE = 0. So: Init -> Enable -> ARR + SyncStatus ->
 * Disable (IER = 0, ARR is kept) -> clear stale flags -> InterruptConfig -> Enable -> Start.
 * Shows: the wake-up path LPTIM1 -> EXTI line 29 (direct, interrupt mode) -> NVIC; Stop entry by
 * the caller (PWR_SetLowPowerMode + SLEEPDEEP + WFI); the console is drained before Stop
 * (USART_Disable returns BUSY until the last frame has left) and enabled again after the
 * wake-up. The handler clears ARRM with LPTIM_ClearFlags (allowed in the ISR with ARRMIE set).
 * Debugger: in Stop the debug connection drops unless DBGMCU low-power debug is set; run the
 * example without a debug session. LPTIM is missing on the value line (SPL_G0_HAS_LPTIM). */
#include "ex_board.h"

#if SPL_G0_HAS_LPTIM

/* LPTIM1 shares its vector with TIM6 / DAC where TIM6 exists (G051..G0C1), G031 / G041 have
 * their own LPTIM1 vector. */
#if defined(TIM6)
#define LPTIM1_IRQ TIM6_DAC_LPTIM1_IRQn
#define LPTIM1_HANDLER TIM6_DAC_LPTIM1_IRQHandler
#else
#define LPTIM1_IRQ LPTIM1_IRQn
#define LPTIM1_HANDLER LPTIM1_IRQHandler
#endif

#define EXTI_LINE_LPTIM1 29U /* RM0444 Table 65, direct line */
#define LPTIM_PRESC_DIV32 5U
#define WAKE_ARR 999U
#define SYNC_TIMEOUT_MS 10U

static volatile uint32_t g_wakeups;
static LPTIM_SyncTypeDef g_sync;

void LPTIM1_HANDLER(void);

void LPTIM1_HANDLER(void)
{
    uint32_t flags = 0U;

    EX_CHECK(LPTIM_GetFlags(LPTIM1, &flags));
    if ((flags & LPTIM_ISR_ARRM) != 0U)
    {
        EX_CHECK(LPTIM_ClearFlags(LPTIM1, LPTIM_ISR_ARRM));
        g_wakeups++;
    }
}

static void LptimInit(void)
{
    LPTIM_InitTypeDef init;
    uint8_t ready = 0U;

    EX_CHECK(RCC_StartOsc(RCC_OSC_LSI));
    EX_WAIT_FLAG(RCC_GetOscReady(RCC_OSC_LSI, &ready), ready, 10U);
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_LPTIM1, RCC_KSRC_LSI));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_LPTIM1));

    init.clock_source = LPTIM_CLOCK_INTERNAL;
    init.clock_polarity = LPTIM_CKPOL_RISING;
    init.clock_filter = 0U;
    init.trigger_filter = 0U;
    init.prescaler = LPTIM_PRESC_DIV32;
    init.trigger_source = 0U;
    init.trigger_edge = LPTIM_TRIGGER_SOFTWARE;
    init.timeout = 0U;
    init.set_once = 0U;
    init.polarity = 0U;
    init.preload = 0U;
    init.count_external = 0U;
    init.encoder = 0U;
    EX_CHECK(LPTIM_Init(LPTIM1, &init));

    /* ARR with ENABLE = 1 and IER = 0. */
    EX_CHECK(LPTIM_Enable(LPTIM1));
    EX_WAIT(LPTIM_SetAutoReload(LPTIM1, &g_sync, WAKE_ARR), SYNC_TIMEOUT_MS);
    EX_WAIT(LPTIM_SyncStatus(LPTIM1, &g_sync), SYNC_TIMEOUT_MS);

    /* IER with ENABLE = 0. Disable with IER = 0 is a plain CR = 0; the sync state restarts. */
    EX_CHECK(LPTIM_Disable(LPTIM1));
    g_sync.arr_pending = 0U;
    g_sync.cmp_pending = 0U;
    EX_CHECK(LPTIM_ClearFlags(LPTIM1, LPTIM_FLAGS_CLEARABLE)); /* stale flags, IER still 0 */
    EX_CHECK(LPTIM_InterruptConfig(LPTIM1, LPTIM_IER_ARRMIE));

    EX_CHECK(EXTI_LineConfig(EXTI_LINE_LPTIM1, EXTI_TRIGGER_NONE, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_SetIrqPriority(LPTIM1_IRQ, 1U));
    EX_CHECK(NVIC_ClearPending(LPTIM1_IRQ)); /* NVIC_Enable caller duty */
    EX_CHECK(NVIC_Enable(LPTIM1_IRQ));

    EX_CHECK(LPTIM_Enable(LPTIM1));
    /* The timer is enabled two counter clocks (2 ms at ~1 kHz) after ENABLE = 1; a start bit
     * written earlier is lost (RM0444 26.4.13). No write is acknowledged here, so wait. */
    Ex_DelayMs(5U);
    EX_CHECK(LPTIM_Start(LPTIM1, LPTIM_START_CONTINUOUS));
}

int main(void)
{
    uint32_t shown = 0U;

    Ex_Init();
    Ex_Print("\r\nLPTIM_StopWakeup: Stop 1, LPTIM1 (LSI) wakes the MCU about every second\r\n");
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR));
    LptimInit();
    /* Stop 1 at the next deep sleep (HSIDIV = 1 after reset, required by ES0548 2.2.4). */
    EX_CHECK(PWR_SetLowPowerMode(PWR_LPM_STOP1));

    for (;;)
    {
        uint32_t now = g_wakeups;

        if (now != shown)
        {
            shown = now;
            Ex_Print("wake-up ");
            Ex_PrintU32(shown);
            Ex_Print("\r\n");
            Ex_LedToggle();
        }
        /* Drain the console: in Stop the USART kernel clock stops and a frame would be cut. */
        EX_WAIT(USART_Disable(EX_CONSOLE), 10U);
        SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
        /* Interrupts off between the last check and WFI: a wake-up counted after the check would
         * otherwise stay unprinted until the next one. A pending IRQ still ends WFI with
         * PRIMASK = 1; its handler runs at __enable_irq. */
        __disable_irq();
        if (g_wakeups == shown)
        {
            __WFI(); /* any interrupt wakes the core (SysTick too, then the loop stops again) */
        }
        __enable_irq();
        SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;
        Ex_ConsoleInit(); /* SYSCLK is HSI16 again after Stop: same console clock */
    }
}

#else /* no LPTIM on this SKU */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nLPTIM_StopWakeup: needs a SKU with LPTIM\r\n");
    for (;;)
    {
    }
}

#endif
