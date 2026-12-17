/* SPDX-License-Identifier: MIT */
/* COMP_Threshold: COMP1 compares PA1 (Arduino A1) with 1/2 VREFINT (about 0.61 V) with medium
 * hysteresis. The comparator output drives PA6 (Arduino D12) directly in hardware (no CPU in the
 * path) and raises EXTI line 17 on both edges; the interrupt handler copies the level to the LED
 * and counts the edges, the main loop prints every change.
 *
 * Shows: the COMP caller duties: SYSCFG clock (COMP has no own clock bit), analog mode on the
 * input pin, alternate function AF7 (COMP1_OUT, device datasheet AF table) on the output pin, the
 * start-up wait after COMP_Enable (comparator and VREFINT scaler, datasheet), EXTI line 17 with
 * both edges selected and a stale pending bit cleared before unmasking, NVIC ADC1_COMP_IRQn (the
 * vector is shared with ADC1, COMP2 and COMP3); hysteresis so a slow or noisy input crossing the
 * threshold gives one clean edge, not a burst. */
#include "ex_board.h"

#if SPL_G0_HAS_COMP

#define COMP1_INP_PA1 2U /* INPSEL 2 = PA1 (RM0444 COMP1 input table) */
#define COMP1_OUT_AF 7U  /* PA6 AF7 = COMP1_OUT (device datasheet) */
#define COMP1_EXTI_LINE 17U
#define HYST_MEDIUM 2U

static volatile uint32_t g_rising;
static volatile uint32_t g_falling;
static volatile uint8_t g_level; /* COMP1 output seen by the handler */

void ADC1_COMP_IRQHandler(void);

void ADC1_COMP_IRQHandler(void)
{
    uint8_t rising = 0U;
    uint8_t falling = 0U;
    uint8_t level = 0U;

    EX_CHECK(EXTI_GetPendingEdges(COMP1_EXTI_LINE, &rising, &falling));
    if ((rising != 0U) || (falling != 0U))
    {
        EX_CHECK(EXTI_ClearPending(COMP1_EXTI_LINE));
        g_rising += (uint32_t)rising;
        g_falling += (uint32_t)falling;
        EX_CHECK(COMP_GetOutput(COMP1, &level));
        g_level = level;
        Ex_Led(level);
    }
}

static void PinsInit(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 1U; /* PA1: COMP1_INP */
    pin.mode = (uint32_t)GPIO_MODE_ANALOG;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    GPIO_StructInit(&pin);
    pin.pins = 1UL << 6U; /* PA6: COMP1_OUT */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_HIGH;
    pin.alternate = COMP1_OUT_AF;
    EX_CHECK(GPIO_Init(GPIOA, &pin));
}

int main(void)
{
    COMP_ConfigTypeDef cfg = {0};
    uint32_t shown_r = 0U;
    uint32_t shown_f = 0U;
    uint8_t level = 0U;

    Ex_Init();
    Ex_Print("\r\nCOMP_Threshold: PA1 vs 1/2 VREFINT, output on PA6, EXTI 17\r\n");
    PinsInit();

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG)); /* clocks COMP (and VREFBUF) */
    cfg.inp_sel = COMP1_INP_PA1;
    cfg.inm_sel = COMP_INM_1_2_VREFINT;
    cfg.hysteresis = HYST_MEDIUM;
    cfg.polarity = COMP_POL_NON_INVERTED; /* output high when PA1 > threshold */
    cfg.blanking = COMP_BLANK_NONE;
    cfg.power_mode = COMP_POWER_HIGH_SPEED;
    cfg.window_mode = 0U;
    cfg.window_out = 0U;
    EX_CHECK(COMP_Config(COMP1, &cfg));
    EX_CHECK(COMP_Enable(COMP1));
    Ex_DelayMs(1U); /* scaler tSTART_SCALER 200 us + comparator tSTART 5 us max */

    EX_CHECK(EXTI_ClearPending(COMP1_EXTI_LINE)); /* an edge latched during start-up */
    EX_CHECK(EXTI_LineConfig(COMP1_EXTI_LINE, EXTI_TRIGGER_BOTH, EXTI_MODE_INTERRUPT));
    EX_CHECK(COMP_GetOutput(COMP1, &level)); /* before the IRQ is enabled */
    g_level = level;
    Ex_Led(level);
    Ex_Print((level != 0U) ? "start: PA1 above threshold\r\n" : "start: PA1 below threshold\r\n");
    EX_CHECK(NVIC_SetIrqPriority(ADC1_COMP_IRQn, 1U));
    EX_CHECK(NVIC_ClearPending(ADC1_COMP_IRQn)); /* NVIC_Enable caller duty */
    EX_CHECK(NVIC_Enable(ADC1_COMP_IRQn));

    for (;;)
    {
        uint32_t r = g_rising;
        uint32_t f = g_falling;

        if ((r != shown_r) || (f != shown_f))
        {
            shown_r = r;
            shown_f = f;
            level = g_level; /* COMP1 is read only in the handler from now on (serialized) */
            Ex_Print((level != 0U) ? "PA1 above" : "PA1 below");
            Ex_Print(" threshold, rising edges ");
            Ex_PrintU32(r);
            Ex_Print(", falling edges ");
            Ex_PrintU32(f);
            Ex_Print("\r\n");
        }
        __WFI();
    }
}

#else /* no comparator on this SKU */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nCOMP_Threshold: needs a SKU with COMP\r\n");
    for (;;)
    {
    }
}

#endif
