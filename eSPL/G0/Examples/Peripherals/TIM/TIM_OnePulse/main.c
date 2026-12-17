/* SPDX-License-Identifier: MIT */
/* TIM_OnePulse: each press of the user button B1 starts one pulse of fixed delay and width on
 * TIM2 CH1 (PA5, the LED LD4): 100 ms after the press the LED lights for exactly 500 ms.
 * Timer clock 16 MHz: PSC 15999 -> 1 kHz counter (1 ms per count).
 *   PWM mode 2: output inactive while CNT < CCR1, active from CCR1 to ARR.
 *   CCR1 = 100 -> 100 ms delay, ARR = 599 -> width = ARR + 1 - CCR1 = 500 ms.
 * One-pulse mode (OPM): the hardware clears CEN at the update event that ends the pulse; the
 * counter stays at 0 and the output inactive until the next start.
 * Shows: TIM_CounterInit with one_pulse = 1; a start is TIM_Enable(1) in software (B1 on PC13 is
 * not a timer input pin); TIM_Enable returns SPL_BUSY while a pulse runs, so a second press
 * during the pulse is reported, not merged into the running pulse. TIM2 is missing on the value
 * line (G030 / G050 / G070 / G0B0): the example is guarded with defined(TIM2). */
#include "ex_board.h"

#if defined(TIM2)

#define PULSE_DELAY_MS 100U
#define PULSE_WIDTH_MS 500U
#define COUNTER_HZ 1000UL

static void OnePulseInit(uint32_t tim_hz)
{
    GPIO_InitTypeDef pin;
    TIM_BaseInitTypeDef base;
    TIM_CounterInitTypeDef counter;
    TIM_OCInitTypeDef oc;

    /* PA5 from GPIO output (ex_board) to AF2 = TIM2_CH1. */
    GPIO_StructInit(&pin);
    pin.pins = 1UL << EX_LED_PIN;
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.alternate = 2U;
    EX_CHECK(GPIO_Init(EX_LED_PORT, &pin));

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM2));
    base.prescaler = (tim_hz / COUNTER_HZ) - 1U;
    base.period = (PULSE_DELAY_MS + PULSE_WIDTH_MS) - 1U;
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(TIM2, &base));

    counter.mode = (uint32_t)TIM_COUNTER_UP;
    counter.clock_division = 0U;
    counter.one_pulse = 1U; /* OPM: stop at the next update event */
    counter.uif_remap = 0U;
    EX_CHECK(TIM_CounterInit(TIM2, &counter));

    oc.mode = (uint32_t)TIM_OC_PWM2; /* active while CNT >= CCR1 */
    oc.compare = PULSE_DELAY_MS;
    oc.inverted = 0U;
    oc.preload = 0U;
    EX_CHECK(TIM_OutputCompareInit(TIM2, 1U, &oc));
    EX_CHECK(TIM_ChannelEnable(TIM2, 1U, 1U));
    /* Loads PSC / ARR and sets CNT = 0; with OPM the counter is not started (CEN stays 0). */
    EX_CHECK(TIM_GenerateUpdate(TIM2));
}

int main(void)
{
    RCC_ClocksTypeDef clocks;
    uint32_t pulses = 0U;
    uint8_t was_pressed = 0U;

    Ex_Init();
    Ex_Print("\r\nTIM_OnePulse: press B1 -> 500 ms pulse on PA5 (LD4) after 100 ms\r\n");
    EX_CHECK(RCC_GetClocks(0U, &clocks));
    OnePulseInit(clocks.tim_pclk_hz);

    for (;;)
    {
        uint8_t pressed = Ex_ButtonPressed();

        if ((pressed != 0U) && (was_pressed == 0U))
        {
            SPL_Status status = TIM_Enable(TIM2, 1U); /* software trigger of one pulse */

            if (status == SPL_OK)
            {
                pulses++;
                Ex_Print("pulse ");
                Ex_PrintU32(pulses);
                Ex_Print("\r\n");
            }
            else if (status == SPL_BUSY)
            {
                Ex_Print("pulse still running, press ignored\r\n");
            }
            else
            {
                Ex_Fatal(status, (uint32_t)__LINE__);
            }
        }
        was_pressed = pressed;
        Ex_DelayMs(20U); /* sampling period = debounce time of the button */
    }
}

#else /* no TIM2 on this SKU */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nTIM_OnePulse: needs a SKU with TIM2\r\n");
    for (;;)
    {
    }
}

#endif
