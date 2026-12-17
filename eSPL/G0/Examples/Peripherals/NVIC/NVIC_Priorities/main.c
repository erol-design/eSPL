/* SPDX-License-Identifier: MIT */
/* NVIC_Priorities: two real interrupt sources, TIM14 update (TIM14_IRQn) and EXTI line 2
 * (EXTI2_3_IRQn, raised by software), run three times with different priorities. The handlers
 * write a trace (T = TIM14 enter, t = TIM14 exit, E = EXTI enter, e = EXTI exit, p = EXTI seen
 * pending inside TIM14); the main loop prints it and compares it with the expected order:
 *
 *   A  TIM14 prio 3, EXTI prio 1, TIM14 handler raises EXTI   "TEet"   EXTI preempts TIM14
 *   B  TIM14 prio 1, EXTI prio 3, TIM14 handler raises EXTI   "TptEe"  EXTI waits (pending)
 *   C  both prio 2, raised together with interrupts masked     "EeTt"   lower IRQ number first
 *
 * Shows: Cortex-M0+ has 2 priority bits (0..3, 0 = most urgent) and no grouping or sub-priority:
 * a higher priority preempts, an equal or lower one waits, and among equal pending priorities
 * the lower exception number wins (EXTI2_3_IRQn 6 before TIM14_IRQn 19). NVIC_SetIrqPriority is a
 * read-modify-write of a word shared by four IRQs: priorities are changed here only while both
 * IRQs are disabled. Stale flags and the NVIC pending bit are cleared before enabling (caller
 * duty). TIM_GenerateUpdate is used as the TIM14 trigger: it sets UIF, and with UIE = 1 that
 * raises the interrupt even though the counter never runs. TIM14 and both vectors exist on
 * every G0 SKU. */
#include "ex_board.h"

#define SW_LINE 2U /* EXTI line 2: configurable, no pin used (no edge selected) */
#define TRACE_SIZE 16U

static volatile char g_trace[TRACE_SIZE];
static volatile uint32_t g_len;
static volatile uint8_t g_raise_exti; /* TIM14 handler raises EXTI line 2 */

void TIM14_IRQHandler(void);
void EXTI2_3_IRQHandler(void);

static void Trace(char c)
{
    if (g_len < (TRACE_SIZE - 1U))
    {
        g_trace[g_len] = c;
        g_len++;
    }
}

void TIM14_IRQHandler(void)
{
    uint8_t pending = 0U;

    Trace('T');
    EX_CHECK(TIM_ClearUpdate(TIM14));
    if (g_raise_exti != 0U)
    {
        EX_CHECK(EXTI_SoftwareTrigger(SW_LINE));
        /* With a higher EXTI priority the EXTI handler has already run here (preemption). */
        EX_CHECK(NVIC_GetPending(EXTI2_3_IRQn, &pending));
        if (pending != 0U)
        {
            Trace('p');
        }
    }
    Trace('t');
}

void EXTI2_3_IRQHandler(void)
{
    Trace('E');
    EX_CHECK(EXTI_ClearPending(SW_LINE));
    Trace('e');
}

static void SetPriorities(uint32_t tim14, uint32_t exti)
{
    uint32_t p_tim = 0U;
    uint32_t p_exti = 0U;

    EX_CHECK(NVIC_Disable(TIM14_IRQn));
    EX_CHECK(NVIC_Disable(EXTI2_3_IRQn));
    EX_CHECK(NVIC_SetIrqPriority(TIM14_IRQn, tim14));
    EX_CHECK(NVIC_SetIrqPriority(EXTI2_3_IRQn, exti));
    EX_CHECK(NVIC_GetIrqPriority(TIM14_IRQn, &p_tim));
    EX_CHECK(NVIC_GetIrqPriority(EXTI2_3_IRQn, &p_exti));
    EX_CHECK(NVIC_Enable(TIM14_IRQn));
    EX_CHECK(NVIC_Enable(EXTI2_3_IRQn));
    Ex_Print("  priorities read back: TIM14 ");
    Ex_PrintU32(p_tim);
    Ex_Print(", EXTI2_3 ");
    Ex_PrintU32(p_exti);
    Ex_Print("\r\n");
}

static uint8_t RunCase(const char *title, uint32_t prio_tim, uint32_t prio_exti, uint8_t together,
                       const char *expected)
{
    uint32_t i = 0U;
    uint8_t ok = 1U;

    Ex_Print(title);
    Ex_Print("\r\n");
    SetPriorities(prio_tim, prio_exti);
    g_len = 0U;
    if (together == 0U)
    {
        g_raise_exti = 1U;
        EX_CHECK(TIM_GenerateUpdate(TIM14)); /* UIF -> TIM14 interrupt */
    }
    else
    {
        g_raise_exti = 0U;
        __disable_irq();
        EX_CHECK(TIM_GenerateUpdate(TIM14));
        EX_CHECK(EXTI_SoftwareTrigger(SW_LINE));
        __enable_irq(); /* both pending at the same priority */
    }
    Ex_DelayMs(5U);
    g_trace[g_len] = '\0';

    Ex_Print("  trace \"");
    while (g_trace[i] != '\0')
    {
        char c[2];

        c[0] = g_trace[i];
        c[1] = '\0';
        Ex_Print(c);
        i++;
    }
    Ex_Print("\", expected \"");
    Ex_Print(expected);
    i = 0U;
    while ((expected[i] != '\0') || (g_trace[i] != '\0'))
    {
        if (expected[i] != g_trace[i])
        {
            ok = 0U;
            break;
        }
        i++;
    }
    Ex_Print((ok != 0U) ? "\"  OK\r\n" : "\"  FAILED\r\n");
    return ok;
}

int main(void)
{
    TIM_BaseInitTypeDef base;
    uint32_t systick_prio = 0U;
    uint8_t all_ok = 1U;

    Ex_Init();
    Ex_Print("\r\nNVIC_Priorities: preemption on Cortex-M0+ (2 priority bits)\r\n");
    EX_CHECK(NVIC_GetIrqPriority(SysTick_IRQn, &systick_prio));
    Ex_Print("SysTick priority ");
    Ex_PrintU32(systick_prio);
    Ex_Print(" (CMSIS SysTick_Config sets the lowest)\r\n");

    /* TIM14: counter never enabled, UG only. */
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM14));
    base.prescaler = 0U;
    base.period = 0xFFFFU;
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(TIM14, &base));
    EX_CHECK(TIM_ClearUpdate(TIM14));
    EX_CHECK(TIM_UpdateInterrupt(TIM14, 1U));

    /* EXTI line 2: software trigger only. */
    EX_CHECK(EXTI_ClearPending(SW_LINE));
    EX_CHECK(EXTI_LineConfig(SW_LINE, EXTI_TRIGGER_NONE, EXTI_MODE_INTERRUPT));

    EX_CHECK(NVIC_ClearPending(TIM14_IRQn));
    EX_CHECK(NVIC_ClearPending(EXTI2_3_IRQn));

    if (RunCase("A: TIM14 low (3), EXTI high (1)", 3U, 1U, 0U, "TEet") == 0U)
    {
        all_ok = 0U;
    }
    if (RunCase("B: TIM14 high (1), EXTI low (3)", 1U, 3U, 0U, "TptEe") == 0U)
    {
        all_ok = 0U;
    }
    if (RunCase("C: both 2, pending together", 2U, 2U, 1U, "EeTt") == 0U)
    {
        all_ok = 0U;
    }

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = all OK, fast blink = an order differed */
        Ex_DelayMs((all_ok != 0U) ? 1000U : 100U);
    }
}
