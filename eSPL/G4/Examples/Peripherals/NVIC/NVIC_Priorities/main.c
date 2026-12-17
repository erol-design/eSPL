/* SPDX-License-Identifier: MIT */
/* NVIC_Priorities: preemption priority, subpriority and priority grouping on the Cortex-M4
 * (4 priority bits on STM32G4), checked by a trace. Two interrupts raised by software, EXTI line
 * 0 (EXTI0_IRQn = 6, "X") and EXTI line 1 (EXTI1_IRQn = 7, "Y"), run six cases. The handlers
 * write X / x (X enter / exit) and Y / y; "p" = Y found still pending at the end of X, "b" = Y
 * found pending in thread mode while BASEPRI masks it. The trace is compared with the expected
 * one:
 *   grouping 2 (NVIC_PRIOGROUP_2: 2 preemption bits 0..3, 2 subpriority bits 0..3)
 *   A  X pre 2 / Y pre 1, X raises Y            "XYyx"   lower preempt value preempts
 *   B  X pre 1 sub 3 / Y pre 1 sub 0, X raises Y "XpxYy"  subpriority never preempts
 *   C  X pre 1 sub 2 / Y pre 1 sub 1, together  "YyXx"   subpriority orders pending IRQs
 *   D  both pre 1 sub 1, together               "XxYy"   equal: lower IRQ number first
 *   E  BASEPRI = preempt 1, Y (pre 1) raised    "bYy"    masked until BASEPRI is cleared
 *   grouping 0 (no preemption bits), the priorities of case A left as they are:
 *   F  X raises Y                               "XpxYy"  same IPR values, no preemption now
 * Case F is why NVIC_SetGrouping belongs at start-up before any priority (header: changing the
 * grouping re-interprets every priority already programmed). The grouping is set back to
 * NVIC_PRIOGROUP_4 (reset value) at the end.
 * The EXTI lines are raised with EXTI_SoftwareTrigger; EXTI_TRIGGER_NONE keeps the default pin
 * sources (PA0, PA1) out of it. In a handler the raised interrupt has a bounded delay loop of
 * about 200 cycles to arrive (EXTI on APB2, then the NVIC) before the "still pending" check.
 * Shows: NVIC_SetGrouping / NVIC_GetGrouping, NVIC_SetIrqPriority encoding for the current
 * grouping and NVIC_GetIrqPriority decoding, priorities changed only while both IRQs are
 * disabled, EXTI and NVIC pending bits cleared before NVIC_Enable (KSM-12), NVIC_GetPending,
 * the handler clearing its EXTI pending bit and a DSB before returning (ERRATA ES0431 2.1.3).
 * DRIVER GAP: the NVIC driver has no BASEPRI API; CMSIS __set_BASEPRI and NVIC_EncodePriority
 * are used directly in case E. */
#include "ex_board.h"

#define LINE_X 0U
#define LINE_Y 1U
#define IRQ_X EXTI0_IRQn
#define IRQ_Y EXTI1_IRQn
#define TRACE_SIZE 16U
#define ARRIVE_LOOPS 50U /* about 200 cycles: the software-raised IRQ reaches the core */

static volatile char g_trace[TRACE_SIZE];
static volatile uint32_t g_len;
static volatile uint8_t g_raise_y; /* the X handler raises Y */

void EXTI0_IRQHandler(void);
void EXTI1_IRQHandler(void);

static void Trace(char c)
{
    if (g_len < (TRACE_SIZE - 1U))
    {
        g_trace[g_len] = c;
        g_len++;
    }
}

static void Arrive(void)
{
    volatile uint32_t i;

    for (i = 0U; i < ARRIVE_LOOPS; i++)
    {
    }
}

void EXTI0_IRQHandler(void)
{
    uint8_t pending = 0U;

    Trace('X');
    EX_CHECK(EXTI_ClearPending(LINE_X));
    if (g_raise_y != 0U)
    {
        EX_CHECK(EXTI_SoftwareTrigger(LINE_Y));
        Arrive(); /* with a more urgent preemption priority Y runs inside this loop */
        EX_CHECK(NVIC_GetPending(IRQ_Y, &pending));
        if (pending != 0U)
        {
            Trace('p');
        }
    }
    Trace('x');
    __DSB(); /* ERRATA ES0431 2.1.3: no buffered store at the exception return */
}

void EXTI1_IRQHandler(void)
{
    Trace('Y');
    EX_CHECK(EXTI_ClearPending(LINE_Y));
    Trace('y');
    __DSB();
}

static void SetPriorities(uint32_t x_pre, uint32_t x_sub, uint32_t y_pre, uint32_t y_sub)
{
    EX_CHECK(NVIC_Disable(IRQ_X));
    EX_CHECK(NVIC_Disable(IRQ_Y));
    EX_CHECK(NVIC_SetIrqPriority(IRQ_X, x_pre, x_sub));
    EX_CHECK(NVIC_SetIrqPriority(IRQ_Y, y_pre, y_sub));
    EX_CHECK(NVIC_Enable(IRQ_X));
    EX_CHECK(NVIC_Enable(IRQ_Y));
}

static void PrintPriorities(void)
{
    NVIC_PriorityGroupTypeDef group = NVIC_PRIOGROUP_0;
    uint32_t pre = 0U;
    uint32_t sub = 0U;

    EX_CHECK(NVIC_GetGrouping(&group));
    Ex_Print("  grouping ");
    Ex_PrintU32((uint32_t)group);
    EX_CHECK(NVIC_GetIrqPriority(IRQ_X, &pre, &sub));
    Ex_Print(", X pre/sub ");
    Ex_PrintU32(pre);
    Ex_Print("/");
    Ex_PrintU32(sub);
    EX_CHECK(NVIC_GetIrqPriority(IRQ_Y, &pre, &sub));
    Ex_Print(", Y pre/sub ");
    Ex_PrintU32(pre);
    Ex_Print("/");
    Ex_PrintU32(sub);
    Ex_Print("\r\n");
}

typedef enum
{
    RAISE_FROM_X = 0, /* X handler raises Y */
    RAISE_TOGETHER,   /* both raised with interrupts masked */
    RAISE_BASEPRI     /* Y raised in thread mode under BASEPRI */
} RaiseTypeDef;

static uint8_t RunCase(const char *title, RaiseTypeDef raise, const char *expected)
{
    uint32_t i = 0U;
    uint8_t ok = 1U;
    uint8_t pending = 0U;

    Ex_Print(title);
    Ex_Print("\r\n");
    PrintPriorities();
    g_len = 0U;
    if (raise == RAISE_FROM_X)
    {
        g_raise_y = 1U;
        EX_CHECK(EXTI_SoftwareTrigger(LINE_X));
    }
    else if (raise == RAISE_TOGETHER)
    {
        g_raise_y = 0U;
        __disable_irq();
        EX_CHECK(EXTI_SoftwareTrigger(LINE_Y)); /* Y first: the order of raising is not */
        EX_CHECK(EXTI_SoftwareTrigger(LINE_X)); /* the order of running */
        Arrive();
        __enable_irq(); /* both pending: the NVIC picks by priority */
    }
    else
    {
        /* BASEPRI masks every exception whose preemption priority is not more urgent than
         * the value: preemption 1 (encoded for the current grouping, upper 4 bits). */
        uint32_t group = NVIC_GetPriorityGrouping();

        g_raise_y = 0U;
        __set_BASEPRI(NVIC_EncodePriority(group, 1U, 0U) << (8U - __NVIC_PRIO_BITS));
        __ISB();
        EX_CHECK(EXTI_SoftwareTrigger(LINE_Y));
        Arrive();
        EX_CHECK(NVIC_GetPending(IRQ_Y, &pending));
        if (pending != 0U)
        {
            Trace('b');
        }
        __set_BASEPRI(0U); /* unmask: Y runs now */
        __ISB();
    }
    Ex_DelayMs(2U);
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
    uint32_t pre = 0U;
    uint32_t sub = 0U;
    uint8_t all_ok = 1U;

    Ex_Init();
    Ex_Print("\r\nNVIC_Priorities: preemption, subpriority, grouping (Cortex-M4, 4 bits)\r\n");

    /* Software-only EXTI lines: no edge selected, interrupt mask set. */
    EX_CHECK(EXTI_ClearPending(LINE_X));
    EX_CHECK(EXTI_ClearPending(LINE_Y));
    EX_CHECK(EXTI_LineConfig(LINE_X, EXTI_TRIGGER_NONE, EXTI_MODE_INTERRUPT));
    EX_CHECK(EXTI_LineConfig(LINE_Y, EXTI_TRIGGER_NONE, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_ClearPending(IRQ_X));
    EX_CHECK(NVIC_ClearPending(IRQ_Y));

    /* Start-up order: grouping first, then the priorities. */
    EX_CHECK(NVIC_SetGrouping(NVIC_PRIOGROUP_2));
    EX_CHECK(NVIC_GetIrqPriority(SysTick_IRQn, &pre, &sub));
    Ex_Print("SysTick pre/sub ");
    Ex_PrintU32(pre);
    Ex_Print("/");
    Ex_PrintU32(sub);
    Ex_Print(" (CMSIS SysTick_Config sets the least urgent value)\r\n");

    SetPriorities(2U, 0U, 1U, 0U);
    all_ok = (uint8_t)(all_ok & RunCase("A: X pre 2, Y pre 1, X raises Y", RAISE_FROM_X, "XYyx"));
    SetPriorities(1U, 3U, 1U, 0U);
    all_ok = (uint8_t)(all_ok &
                       RunCase("B: same pre 1, Y sub 0 better, X raises Y", RAISE_FROM_X, "XpxYy"));
    SetPriorities(1U, 2U, 1U, 1U);
    all_ok = (uint8_t)(all_ok & RunCase("C: same pre 1, Y sub 1 better, pending together",
                                        RAISE_TOGETHER, "YyXx"));
    SetPriorities(1U, 1U, 1U, 1U);
    all_ok = (uint8_t)(all_ok & RunCase("D: all equal, pending together", RAISE_TOGETHER, "XxYy"));
    all_ok = (uint8_t)(all_ok & RunCase("E: BASEPRI at pre 1, Y raised", RAISE_BASEPRI, "bYy"));

    SetPriorities(2U, 0U, 1U, 0U); /* case A again ... */
    EX_CHECK(NVIC_Disable(IRQ_X));
    EX_CHECK(NVIC_Disable(IRQ_Y));
    EX_CHECK(NVIC_SetGrouping(NVIC_PRIOGROUP_0)); /* ... re-read with 0 preemption bits */
    EX_CHECK(NVIC_Enable(IRQ_X));
    EX_CHECK(NVIC_Enable(IRQ_Y));
    all_ok = (uint8_t)(all_ok & RunCase("F: case A priorities, grouping 0", RAISE_FROM_X, "XpxYy"));

    EX_CHECK(NVIC_Disable(IRQ_X));
    EX_CHECK(NVIC_Disable(IRQ_Y));
    EX_CHECK(NVIC_SetGrouping(NVIC_PRIOGROUP_4)); /* back to the reset grouping */
    Ex_Print((all_ok != 0U) ? "all cases OK\r\n" : "a case FAILED\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = all OK, fast blink = an order differed */
        Ex_DelayMs((all_ok != 0U) ? 1000U : 100U);
    }
}
