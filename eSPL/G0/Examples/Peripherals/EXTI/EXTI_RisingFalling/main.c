/* SPDX-License-Identifier: MIT */
/* EXTI_RisingFalling: the user button B1 raises an interrupt on both edges. The falling edge
 * (press, PC13 goes low) and the rising edge (release) are told apart by the separate pending
 * registers of the G0 EXTI; the handler time-stamps them and the main loop prints the press
 * duration. Edges closer than 20 ms to the previous accepted edge are counted as contact bounce
 * and ignored; the bounce count is printed too.
 *
 * Shows: EXTI_TRIGGER_BOTH on one line; EXTI_GetPendingEdges returns the rising (RPR) and the
 * falling (FPR) pending bit separately, so no extra GPIO read is needed to know the edge (a pin
 * read in the handler may already see the level after a bounce); the handler clears both pending
 * bits with one EXTI_ClearPending (caller duty); debounce by time stamp in the handler, without a
 * timer. Basic/ex_exti.c uses the falling edge only.
 * ES0548 2.2.6: toggling PC13 disturbs the LSE crystal; this example does not use the LSE. */
#include "ex_board.h"

#define BUTTON_LINE EX_BUTTON_PIN
#define DEBOUNCE_MS 20U

static volatile uint32_t g_press_ms;  /* time stamp of the accepted falling edge */
static volatile uint32_t g_duration;  /* press duration of the last release */
static volatile uint32_t g_releases;  /* accepted releases */
static volatile uint32_t g_bounces;   /* ignored edges */
static volatile uint8_t g_pressed;    /* 1 between accepted press and release */
static volatile uint32_t g_last_edge; /* time stamp of the last accepted edge */

void EXTI4_15_IRQHandler(void);

void EXTI4_15_IRQHandler(void)
{
    uint8_t rising = 0U;
    uint8_t falling = 0U;
    uint32_t now = Ex_Millis();

    EX_CHECK(EXTI_GetPendingEdges(BUTTON_LINE, &rising, &falling));
    EX_CHECK(EXTI_ClearPending(BUTTON_LINE)); /* clears RPR and FPR of the line */

    if (Ex_Expired(g_last_edge, DEBOUNCE_MS) == 0U)
    {
        g_bounces++;
    }
    else if ((falling != 0U) && (g_pressed == 0U))
    {
        g_last_edge = now;
        g_press_ms = now;
        g_pressed = 1U;
        Ex_Led(1U);
    }
    else if ((rising != 0U) && (g_pressed != 0U))
    {
        g_last_edge = now;
        g_duration = now - g_press_ms;
        g_pressed = 0U;
        g_releases++;
        Ex_Led(0U);
    }
    else
    {
        g_bounces++; /* both edges latched, or an edge in the wrong state */
    }
}

int main(void)
{
    uint32_t shown = 0U;
    uint8_t was_pressed = 0U;

    Ex_Init(); /* PC13 input; LED off */
    Ex_Print("\r\nEXTI_RisingFalling: press and release B1, press duration in ms\r\n");

    g_last_edge = Ex_Millis();
    EX_CHECK(EXTI_SetGpioSource(EX_BUTTON_PORT, BUTTON_LINE));
    EX_CHECK(EXTI_ClearPending(BUTTON_LINE));
    EX_CHECK(EXTI_LineConfig(BUTTON_LINE, EXTI_TRIGGER_BOTH, EXTI_MODE_INTERRUPT));
    EX_CHECK(NVIC_ClearPending(EXTI4_15_IRQn));
    EX_CHECK(NVIC_SetIrqPriority(EXTI4_15_IRQn, 1U));
    EX_CHECK(NVIC_Enable(EXTI4_15_IRQn));

    for (;;)
    {
        uint8_t pressed = g_pressed;
        uint32_t releases = g_releases;

        if ((pressed != 0U) && (was_pressed == 0U))
        {
            Ex_Print("pressed\r\n");
        }
        was_pressed = pressed;
        if (releases != shown)
        {
            shown = releases;
            Ex_Print("released after ");
            Ex_PrintU32(g_duration);
            Ex_Print(" ms (presses ");
            Ex_PrintU32(releases);
            Ex_Print(", bounces ignored ");
            Ex_PrintU32(g_bounces);
            Ex_Print(")\r\n");
        }
        __WFI(); /* SysTick or EXTI wakes the loop */
    }
}
