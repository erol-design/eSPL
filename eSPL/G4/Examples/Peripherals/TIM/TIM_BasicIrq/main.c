/* SPDX-License-Identifier: MIT */
/* TIM_BasicIrq: the basic timer TIM6 raises its update interrupt ten times per second; the handler
 * counts the events, the main loop toggles LD2 on every event (5 Hz blink) and prints once per
 * second how many updates arrived against the SysTick time.
 *   Timer clock = APB1 timer clock (16 MHz after reset, HSI16): PSC 1599 -> 10 kHz counter,
 *   ARR 999 -> update every 1000 counts = 100 ms (10 Hz). PSC / ARR come from RCC_GetClocks.
 * Shows:
 *   - TIM_GenerateUpdate loads PSC / ARR (PSC is always preloaded, ARPE = 1 here) and sets UIF
 *     (URS = 0). TIM_UpdateInterrupt refuses to enable the interrupt while this stale UIF is set
 *     (SPL_ERR_STATE, CCL-2 KSM-12: it would fire at once for an event nobody wanted); the example
 *     calls it once on purpose to show the refusal, then clears UIF with TIM_ClearUpdate.
 *   - Before NVIC_Enable: priority, peripheral flag cleared, NVIC pending bit cleared.
 *   - The handler clears UIF with the driver (TIM_ClearUpdate writes SR and reads it back). A raw
 *     "TIM6->SR = 0" without read-back can still sit in the bus write buffer when the handler
 *     returns: the still-set UIF re-enters the handler (bench finding T36 D2 on NUCLEO-G431RB,
 *     APB1 /16). The flag is cleared first, then the work is done, so an update that comes during
 *     the work is not lost.
 *   - TIM6 shares its vector with the DAC1/DAC3 underrun interrupts: the handler checks UIF
 *     (TIM_UpdatePending) and counts an entry without UIF as unexpected (kept visible). */
#include "ex_board.h"

#define COUNTER_HZ 10000UL /* counter clock after the prescaler */
#define UPDATE_HZ 10UL     /* update events per second */
#define REPORT_MS 1000U

static volatile uint32_t g_updates;    /* update events served by the handler */
static volatile uint32_t g_unexpected; /* handler entries without UIF (shared vector) */

void TIM6_DAC_IRQHandler(void);

void TIM6_DAC_IRQHandler(void)
{
    uint8_t pending = 0U;

    EX_CHECK(TIM_UpdatePending(TIM6, &pending));
    if (pending != 0U)
    {
        EX_CHECK(TIM_ClearUpdate(TIM6)); /* first: clear (with read-back), then the work */
        g_updates++;
    }
    else
    {
        g_unexpected++;
    }
}

static void Tim6Init(uint32_t tim_hz)
{
    TIM_BaseInitTypeDef base;
    SPL_Status status;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM6));
    base.prescaler = (tim_hz / COUNTER_HZ) - 1U;
    base.period = (COUNTER_HZ / UPDATE_HZ) - 1U;
    base.auto_reload_preload = 1U;
    EX_CHECK(TIM_BaseInit(TIM6, &base));
    EX_CHECK(TIM_GenerateUpdate(TIM6)); /* PSC / ARR active, CNT = 0, UIF = 1 */

    /* Deliberate check of the KSM-12 rule: the stale UIF from the UG above must block the
     * interrupt enable. Any other result is a fault. */
    status = TIM_UpdateInterrupt(TIM6, 1U);
    if (status != SPL_ERR_STATE)
    {
        Ex_Fatal(status, (uint32_t)__LINE__);
    }
    Ex_Print("UpdateInterrupt with stale UIF: SPL_ERR_STATE (refused as expected)\r\n");

    EX_CHECK(TIM_ClearUpdate(TIM6));
    EX_CHECK(NVIC_SetIrqPriority(TIM6_DAC_IRQn, 2U, 0U));
    EX_CHECK(NVIC_ClearPending(TIM6_DAC_IRQn));
    EX_CHECK(TIM_UpdateInterrupt(TIM6, 1U));
    EX_CHECK(NVIC_Enable(TIM6_DAC_IRQn));
    EX_CHECK(TIM_Enable(TIM6, 1U));
}

int main(void)
{
    RCC_ClocksTypeDef clocks;
    uint32_t last_report;
    uint32_t reported = 0U;
    uint32_t seen = 0U;

    Ex_Init();
    Ex_Print("\r\nTIM_BasicIrq: TIM6 update interrupt at 10 Hz, LD2 toggles per update\r\n");
    EX_CHECK(RCC_GetClocks(EX_HSE_HZ, &clocks));
    Ex_Print("TIM6 clock ");
    Ex_PrintU32(clocks.tim_apb1_hz);
    Ex_Print(" Hz, PSC ");
    Ex_PrintU32((clocks.tim_apb1_hz / COUNTER_HZ) - 1U);
    Ex_Print(", ARR ");
    Ex_PrintU32((COUNTER_HZ / UPDATE_HZ) - 1U);
    Ex_Print("\r\n");
    Tim6Init(clocks.tim_apb1_hz);

    last_report = Ex_Millis();
    for (;;)
    {
        uint32_t now = g_updates;

        if (now != seen)
        {
            seen = now;
            Ex_LedToggle();
        }
        if (Ex_Expired(last_report, REPORT_MS) != 0U)
        {
            uint32_t delta;

            last_report += REPORT_MS;
            delta = now - reported;
            reported = now;
            Ex_Print("t = ");
            Ex_PrintU32(last_report);
            Ex_Print(" ms: ");
            Ex_PrintU32(delta);
            Ex_Print(" updates in the last second (total ");
            Ex_PrintU32(now);
            Ex_Print(", unexpected entries ");
            Ex_PrintU32(g_unexpected);
            /* +-1: the SysTick and TIM6 phases are independent. */
            Ex_Print(((delta + 1U >= UPDATE_HZ) && (delta <= UPDATE_HZ + 1U)) ? ")  OK\r\n"
                                                                              : ")  FAILED\r\n");
        }
    }
}
