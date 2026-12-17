/* SPDX-License-Identifier: MIT */
/* EXTI_RisingFalling: the user button B1 (PC13, pressed = high on MB1367) raises an interrupt on
 * both edges of EXTI line 13. The STM32G4 EXTI has one pending register for both edges (PR1),
 * so the edge direction is not stored by the hardware: the handler only counts the edge and
 * time-stamps it. Debounce by settling time: when no edge has come for 20 ms, the main loop
 * reads the pin level once; a level different from the last accepted one is an accepted press
 * or release (LD2 follows it), every other edge was contact bounce. The press duration and the
 * number of bounce edges are printed.
 *   Debounce: contact bounce of a tactile switch lasts typically < 5 ms; 20 ms of quiet is a
 *   safe margin and still feels instant.
 * Why not read the pin in the handler: during bounce the level read a few microseconds after
 * the edge may already be the opposite one; after 20 ms of quiet the level is the real one
 * (EXTI driver caller duty CCL-2 GPIO-06: with EXTI_TRIGGER_BOTH the caller tells the edges
 * apart).
 * ERRATA ES0431 2.2.8: PC13 transitions disturb the LSE crystal; this example does not use the
 * LSE, and a button press is a rare, slow edge.
 * Shows: SYSCFG clock before EXTI_SetGpioSource (port C -> line 13), the pending bit cleared
 * before the line is unmasked (EXTI_LineConfig) and the NVIC pending bit before NVIC_Enable
 * (KSM-12), the handler checking and clearing only its own line (EXTI15_10 is shared by lines
 * 10..15), and a DSB before the handler returns (EXTI_ClearPending reads PR1 back, but the
 * handler's last stores to g_last_edge / g_edges can still sit in the write buffer; ERRATA
 * ES0431 2.1.3: a buffered store at the exception return can vector a pending IRQ wrongly). */
#include "ex_board.h"

#define BUTTON_LINE ((uint8_t)EX_BUTTON_PIN)
#define BUTTON_IRQ EXTI15_10_IRQn
#define SETTLE_MS 20U

static volatile uint32_t g_edges;     /* every edge, bounces included */
static volatile uint32_t g_last_edge; /* Ex_Millis of the last edge */

void EXTI15_10_IRQHandler(void);

void EXTI15_10_IRQHandler(void)
{
    uint8_t pending = 0U;

    EX_CHECK(EXTI_GetPending(BUTTON_LINE, &pending));
    if (pending != 0U)
    {
        EX_CHECK(EXTI_ClearPending(BUTTON_LINE));
        g_last_edge = Ex_Millis();
        g_edges++;
    }
    __DSB(); /* ERRATA ES0431 2.1.3: no buffered store at the exception return */
}

static void ButtonInterrupt(void)
{
    /* PC13 is already an input without pull (Ex_Init, the board has the pull-down). */
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG)); /* EXTICR lives in SYSCFG */
    EX_CHECK(EXTI_SetGpioSource(EX_BUTTON_PORT, BUTTON_LINE));
    EX_CHECK(EXTI_ClearPending(BUTTON_LINE)); /* stale edge from before */
    EX_CHECK(EXTI_LineConfig(BUTTON_LINE, EXTI_TRIGGER_BOTH, EXTI_MODE_INTERRUPT));

    EX_CHECK(NVIC_SetGrouping(NVIC_PRIOGROUP_4)); /* reset grouping, set explicitly */
    EX_CHECK(NVIC_SetIrqPriority(BUTTON_IRQ, 5U, 0U));
    EX_CHECK(NVIC_ClearPending(BUTTON_IRQ));
    EX_CHECK(NVIC_Enable(BUTTON_IRQ));
}

int main(void)
{
    uint32_t handled = 0U;  /* edges already looked at */
    uint32_t accepted = 0U; /* accepted level changes */
    uint32_t press_ms = 0U;
    uint8_t stable;

    Ex_Init();
    Ex_Print("\r\nEXTI_RisingFalling: press and release B1 (both edges, 20 ms debounce)\r\n");
    stable = Ex_ButtonPressed();
    Ex_Led(stable);
    ButtonInterrupt();

    for (;;)
    {
        uint32_t edges = g_edges;
        uint32_t last = g_last_edge;

        if ((edges != handled) && (Ex_Expired(last, SETTLE_MS) != 0U))
        {
            uint8_t level = Ex_ButtonPressed();

            handled = edges;
            if (level != stable)
            {
                stable = level;
                accepted++;
                Ex_Led(level);
                if (level != 0U)
                {
                    press_ms = last;
                    Ex_Print("pressed\r\n");
                }
                else
                {
                    Ex_Print("released after ");
                    Ex_PrintU32(last - press_ms);
                    Ex_Print(" ms (");
                    Ex_PrintU32(edges);
                    Ex_Print(" edges, ");
                    Ex_PrintU32(edges - accepted);
                    Ex_Print(" of them bounce)\r\n");
                }
            }
            else
            {
                /* An even number of bounce edges: the level is back where it was. */
                Ex_Print("bounce only, level unchanged\r\n");
            }
        }
        __WFI(); /* the 1 ms SysTick or the EXTI interrupt wakes the loop */
    }
}
