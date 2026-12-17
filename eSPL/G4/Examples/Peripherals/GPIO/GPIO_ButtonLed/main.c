/* SPDX-License-Identifier: MIT */
/* GPIO_ButtonLed: the first program of the series. The board helpers start the 1 ms tick, LD2,
 * B1 and the console; the main loop blinks LD2 at 1 Hz while B1 is released and keeps it on while
 * B1 is pressed, and prints every press and release with its time stamp. A second output, PA6,
 * mirrors the button level, configured here with the checked GPIO_Init.
 *   B1 (PC13) is read as a static input: ES0431 2.2.8 advises against toggling PC13 (output
 *   or fast input changes) while the LSE crystal runs; a button press is a slow, rare edge.
 * Shows: caller duty "port clock before GPIO_Init" (RCC_GpioClockEnable), GPIO_StructInit then
 * every field, initial_level written before MODER (no glitch), GPIO_Write / GPIO_Read through
 * BSRR / IDR, every status checked (EX_CHECK). */
#include "ex_board.h"

#define MIRROR_PORT GPIOA
#define MIRROR_PIN 6U

int main(void)
{
    GPIO_InitTypeDef pin;
    uint32_t last_blink;
    uint8_t pressed_before = 0U;

    Ex_Init();
    Ex_Print("\r\nGPIO_ButtonLed: LD2 blinks, B1 keeps it on, PA6 mirrors B1\r\n");

    EX_CHECK(RCC_GpioClockEnable(MIRROR_PORT));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << MIRROR_PIN;
    pin.mode = (uint32_t)GPIO_MODE_OUTPUT;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.initial_level = 0U;
    EX_CHECK(GPIO_Init(MIRROR_PORT, &pin));

    last_blink = Ex_Millis();
    for (;;)
    {
        uint8_t pressed = Ex_ButtonPressed();

        if (pressed != pressed_before)
        {
            pressed_before = pressed;
            EX_CHECK(GPIO_Write(MIRROR_PORT, (uint16_t)(1U << MIRROR_PIN), pressed));
            Ex_Print((pressed != 0U) ? "pressed  at " : "released at ");
            Ex_PrintU32(Ex_Millis());
            Ex_Print(" ms\r\n");
            Ex_DelayMs(20U); /* debounce: ignore contact bounce for 20 ms */
        }
        if (pressed != 0U)
        {
            Ex_Led(1U);
            /* Restart the blink phase: without this, last_blink stays behind during a long
             * press and the catch-up after the release toggles LD2 once per pass (flicker). */
            last_blink = Ex_Millis();
        }
        else if (Ex_Expired(last_blink, 500U) != 0U)
        {
            last_blink += 500U;
            Ex_LedToggle();
        }
        else
        {
            /* nothing to do in this pass */
        }
    }
}
