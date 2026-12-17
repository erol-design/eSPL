/* SPDX-License-Identifier: MIT */
/* LPTIM_StopWakeup: the MCU sleeps in Stop 1 mode; LPTIM1, clocked by the LSI (keeps running in
 * Stop), raises its autoreload-match interrupt about once per second and wakes it up. After each
 * wake-up LD2 toggles and a counter is printed, then the MCU stops again.
 *   Kernel clock LSI ~32 kHz, PRESC /32 -> ~1 kHz, ARR 999 -> ~1 s (LSI 29.5..34 kHz over
 *   temperature and supply: 0.94 .. 1.08 s).
 * Order forced by the driver (ES0431 2.9.2 and RM0440 33.7): ARR is written only with ENABLE = 1
 * and IER = 0, IER only with ENABLE = 0. So: Init -> Enable -> ARR + SyncStatus -> Disable (IER =
 * 0: plain CR = 0, ARR is kept) -> clear stale flags (IER still 0) -> InterruptConfig -> Enable
 * -> two counter clocks -> Start.
 * Shows:
 *   - The wake-up path LPTIM1 -> EXTI line 37 (direct line, RM0440 Table 101: no trigger edge,
 *     no pending bit; interrupt mask set with EXTI_LineConfig) -> NVIC LPTIM1_IRQn.
 *   - The handler clears ARRM with LPTIM_ClearFlags: allowed only inside the LPTIM ISR and only
 *     for flags whose interrupt is enabled (ES0431 2.9.2: otherwise the interrupt line can stick
 *     high and Stop is never entered).
 *   - Stop entry by the caller (the PWR driver only selects the mode): PWR_SetLowPowerMode, the
 *     console drained (Ex_ConsoleIdle: LPUART1 TC; in Stop its HSI16 kernel clock stops and a
 *     frame would be cut, CCL-2 PWR-04), SLEEPDEEP, WFI with interrupts masked so that a wake-up
 *     counted after the last check is not slept over, ISB after WFI (ES0431 2.2.7, needed when
 *     DBG_STOP is set). After the wake-up SYSCLK is HSI16 again, the clock this example runs on,
 *     so nothing has to be restored (with Ex_SystemClock170MHz it would have to run again,
 *     CCL-2 PWR-02a). LD2 keeps its level in Stop (PWR-06b); IWDG is not running (PWR-05).
 *   - LPTIM_Disable is called only in the set-up, with IER = 0 (plain CR = 0). Clearing ENABLE
 *     with an interrupt enabled can freeze the wake-up line (ES0431 2.9.1); the driver then takes
 *     the RCC reset path itself.
 *   - SysTick stops in Stop; its interrupt can only end a WFI that started just before a tick.
 * Debugger: in Stop the debug connection drops unless DBGMCU DBG_STOP is set; run the example
 * without a debug session. */
#include "ex_board.h"

#define EXTI_LINE_LPTIM1 37U /* RM0440 Table 101, direct line */
#define LPTIM_PRESC_DIV32 5U
#define WAKE_ARR 999U
#define SYNC_TIMEOUT_MS 10U    /* a few counter clocks at ~1 kHz */
#define LSI_TIMEOUT_MS 2U      /* tSU(LSI) is at most 130 us */
#define CONSOLE_TIMEOUT_MS 10U /* the last frame needs 87 us at 115200 bit/s */

static volatile uint32_t g_wakeups;
static LPTIM_SyncTypeDef g_sync;

void LPTIM1_IRQHandler(void);

void LPTIM1_IRQHandler(void)
{
    uint32_t flags = 0U;

    EX_CHECK(LPTIM_GetFlags(LPTIM1, &flags));
    if ((flags & LPTIM_ISR_ARRM) != 0U)
    {
        EX_CHECK(LPTIM_ClearFlags(LPTIM1, LPTIM_ISR_ARRM)); /* ARRMIE set: allowed here */
        g_wakeups++;
    }
}

static void LptimInit(void)
{
    LPTIM_InitTypeDef init;
    uint8_t ready = 0U;

    EX_CHECK(RCC_StartOsc(RCC_OSC_LSI));
    EX_WAIT_FLAG(RCC_GetOscReady(RCC_OSC_LSI, &ready), ready, LSI_TIMEOUT_MS);
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_LPTIM1, RCC_KCLK_LSI)); /* LPTIM1 still disabled */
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
    EX_CHECK(NVIC_SetIrqPriority(LPTIM1_IRQn, 1U, 0U));
    EX_CHECK(NVIC_ClearPending(LPTIM1_IRQn)); /* NVIC_Enable caller duty */
    EX_CHECK(NVIC_Enable(LPTIM1_IRQn));

    EX_CHECK(LPTIM_Enable(LPTIM1));
    /* The timer is enabled two counter clocks (2 ms at ~1 kHz) after ENABLE = 1; a start bit
     * written earlier is lost (RM0440 33.4.12). No write is acknowledged here, so wait. */
    Ex_DelayMs(5U);
    EX_CHECK(LPTIM_Start(LPTIM1, LPTIM_START_CONTINUOUS));
}

static void ConsoleDrain(void)
{
    uint32_t start = Ex_Millis();

    while (Ex_ConsoleIdle() == 0U)
    {
        if (Ex_Expired(start, CONSOLE_TIMEOUT_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    }
}

int main(void)
{
    uint32_t shown = 0U;

    Ex_Init();
    Ex_Print("\r\nLPTIM_StopWakeup: Stop 1, LPTIM1 (LSI) wakes the MCU about every second\r\n");
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR));
    LptimInit();
    /* Stop 1 at the next deep sleep. No EXTI configurable line is used, so EXTI_PR1 holds no
     * pending bit that would end the Stop entry at once (RM0440 6.3.6). */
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
        ConsoleDrain();
        SCB->SCR |= SCB_SCR_SLEEPDEEP_Msk;
        /* Interrupts off between the last check and WFI: a wake-up counted after the check would
         * otherwise stay unprinted until the next one. A pending IRQ still ends WFI with
         * PRIMASK = 1; its handler runs at __enable_irq. */
        __disable_irq();
        if (g_wakeups == shown)
        {
            __WFI();
            __ISB(); /* ES0431 2.2.7: wrong fetch after Stop with DBG_STOP set */
        }
        __enable_irq();
        SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk; /* deep sleep only at this WFI */
    }
}
