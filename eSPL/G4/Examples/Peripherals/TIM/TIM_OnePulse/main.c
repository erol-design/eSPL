/* SPDX-License-Identifier: MIT */
/* TIM_OnePulse: each press of the user button B1 starts one pulse of fixed delay and width on
 * TIM2 CH1 (PA5, the LED LD2): 100 ms after the press the LED lights for exactly 500 ms.
 *   Timer clock = APB1 timer clock (16 MHz after reset): PSC 15999 -> 1 kHz counter (1 ms per
 *   count). PWM mode 2: output inactive while CNT < CCR1, active from CCR1 to ARR.
 *   CCR1 = 100 -> 100 ms delay, ARR = 599 -> width = ARR + 1 - CCR1 = 500 ms.
 * One-pulse mode (OPM): the hardware clears CEN at the update event that ends the pulse; the
 * counter is back at 0 and the output inactive until the next start.
 * Shows: TIM_CounterInit with one_pulse = 1; TIM_GenerateUpdate loads PSC / ARR without starting
 * the counter; a start is TIM_Enable(1) in software (B1 on PC13 is not a timer input pin);
 * TIM_Enable returns SPL_BUSY while a pulse runs (OPM = 1 and CEN = 1), so a second press during
 * the pulse is reported, not merged into the running pulse. PA5 is switched from the GPIO output
 * of the board helpers to AF1 (TIM2_CH1): Ex_Led is not used here, the timer owns the LED.
 * B1 (PC13) is read as a static input (errata ES0431 2.2.8 matters only while the LSE runs). */
#include "ex_board.h"

#define PULSE_DELAY_MS 100U
#define PULSE_WIDTH_MS 500U
#define COUNTER_HZ 1000UL
#define TIM2_CH1_AF 1U /* PA5 = TIM2_CH1 (DS12589 AF table) */

static void OnePulseInit(uint32_t tim_hz)
{
    GPIO_InitTypeDef pin;
    TIM_BaseInitTypeDef base;
    TIM_CounterInitTypeDef counter;
    TIM_OCInitTypeDef oc;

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
    /* Loads PSC / ARR and sets CNT = 0; with OPM the counter is not started (CEN stays 0). */
    EX_CHECK(TIM_GenerateUpdate(TIM2));
    EX_CHECK(TIM_ChannelEnable(TIM2, 1U, 1U)); /* OC1REF inactive: CNT 0 < CCR1 */

    /* PA5 from GPIO output (ex_board) to TIM2_CH1, after the channel drives its idle level. */
    GPIO_StructInit(&pin);
    pin.pins = 1UL << EX_LED_PIN;
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.alternate = TIM2_CH1_AF;
    EX_CHECK(GPIO_Init(EX_LED_PORT, &pin));
}

int main(void)
{
    RCC_ClocksTypeDef clocks;
    uint32_t pulses = 0U;
    uint8_t was_pressed = 0U;

    Ex_Init();
    Ex_Print("\r\nTIM_OnePulse: press B1 -> 500 ms pulse on PA5 (LD2) after 100 ms\r\n");
    EX_CHECK(RCC_GetClocks(EX_HSE_HZ, &clocks));
    OnePulseInit(clocks.tim_apb1_hz);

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
