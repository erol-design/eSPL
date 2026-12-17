/* SPDX-License-Identifier: MIT */
/* TIM_Encoder: TIM3 counts a quadrature encoder on PA6 (A, TIM3_CH1) and PA7 (B, TIM3_CH2) in x4
 * mode (every edge of A and B is one count). ARR = 399 gives the count range of a 100-line
 * encoder (400 counts per revolution): the counter wraps 399 -> 0 and 0 -> 399.
 * Self test (EX_ENC_SIMULATE = 1): PA0 and PA1 produce the A / B signals in software (wire PA0 to
 * PA6 and PA1 to PA7) and the counter is checked: 25 cycles forward (+100), 10 back (-40), 100
 * forward (+400, one full turn: back to the same count because of the wrap). Afterwards the count
 * is printed whenever it changes. With EX_ENC_SIMULATE = 0 and a real encoder on PA6 / PA7 only
 * the printing remains.
 * Forward = A leads B: (A,B) = 00 -> 10 -> 11 -> 01 -> 00. RM0440 Table 296 (x4, CC1P = CC2P =
 * 0): TI1 rising with TI2 low, TI2 rising with TI1 high, TI1 falling with TI2 high and TI2
 * falling with TI1 low all count up.
 * Shows: the count range set with TIM_BaseInit (ARR) before TIM_EncoderInit, both with the
 * counter stopped and CC1E / CC2E off (driver STATE check); the input filter against contact
 * bounce; TIM_SetCounter only while stopped (a write while running races the counting edge);
 * TIM_GetDirection; pull-ups on the inputs for open-collector encoders (GPIO caller duty). */
#include "ex_board.h"

#ifndef EX_ENC_SIMULATE
#define EX_ENC_SIMULATE 1
#endif

#define ENC_TIM TIM3
#define ENC_AF 2U       /* PA6 TIM3_CH1, PA7 TIM3_CH2 (DS12589 AF table) */
#define ENC_COUNTS 400U /* counts per revolution: 100 lines x 4 */
#define ENC_FILTER 3U   /* ICxF = 0011: fCK_INT, N = 8 (0.5 us at 16 MHz) */
#define SIM_PORT GPIOA
#define SIM_PIN_A 0U /* PA0 -> PA6 */
#define SIM_PIN_B 1U /* PA1 -> PA7 */

static void EncoderInit(void)
{
    GPIO_InitTypeDef pin;
    TIM_BaseInitTypeDef base;
    TIM_EncoderInitTypeDef enc;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 6U) | (1UL << 7U); /* PA6 = TIM3_CH1, PA7 = TIM3_CH2 */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_PULL_UP; /* open-collector encoders need a pull-up */
    pin.alternate = ENC_AF;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM3));
    base.prescaler = 0U;           /* the encoder clocks the counter; PSC 0 = every edge */
    base.period = ENC_COUNTS - 1U; /* counter range 0..399 */
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(ENC_TIM, &base));

    enc.mode = (uint32_t)TIM_ENCODER_X4;
    enc.ti1_inverted = 0U;
    enc.ti2_inverted = 0U;
    enc.ti1_filter = ENC_FILTER;
    enc.ti2_filter = ENC_FILTER;
    EX_CHECK(TIM_EncoderInit(ENC_TIM, &enc));
    EX_CHECK(TIM_GenerateUpdate(ENC_TIM)); /* loads PSC / ARR */
    EX_CHECK(TIM_SetCounter(ENC_TIM, 0U)); /* counter stopped: exact start value */
    EX_CHECK(TIM_Enable(ENC_TIM, 1U));
}

static uint32_t ReadCount(void)
{
    uint32_t count = 0U;

    EX_CHECK(TIM_GetCounter(ENC_TIM, &count, (uint8_t *)0)); /* UIF copy not needed */
    return count;
}

#if EX_ENC_SIMULATE

static void SimInit(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(SIM_PORT));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << SIM_PIN_A) | (1UL << SIM_PIN_B);
    pin.mode = (uint32_t)GPIO_MODE_OUTPUT;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.initial_level = 0U; /* (A,B) = 00 */
    EX_CHECK(GPIO_Init(SIM_PORT, &pin));
}

/* Full quadrature cycles; forward = A leads B. One state change per millisecond. */
static void SimCycles(uint32_t cycles, uint8_t forward)
{
    static const uint8_t seq_a[4] = {1U, 1U, 0U, 0U};
    static const uint8_t seq_b[4] = {0U, 1U, 1U, 0U};
    uint32_t c;
    uint32_t s;

    for (c = 0U; c < cycles; c++)
    {
        for (s = 0U; s < 4U; s++)
        {
            /* Backward: B leads A, the same states in the opposite order (01, 11, 10, 00). */
            uint32_t i = (forward != 0U) ? s : ((2U + 4U - s) % 4U);

            /* Only one of A / B changes per step, so the order of the two writes is free. */
            EX_CHECK(GPIO_Write(SIM_PORT, (uint16_t)(1U << SIM_PIN_A), seq_a[i]));
            EX_CHECK(GPIO_Write(SIM_PORT, (uint16_t)(1U << SIM_PIN_B), seq_b[i]));
            Ex_DelayMs(1U);
        }
    }
}

static uint8_t Step(const char *text, uint32_t cycles, uint8_t forward, uint32_t expect)
{
    uint32_t count;
    uint8_t down = 0U;

    SimCycles(cycles, forward);
    count = ReadCount();
    EX_CHECK(TIM_GetDirection(ENC_TIM, &down));
    Ex_Print(text);
    Ex_Print(": count ");
    Ex_PrintU32(count);
    Ex_Print((down != 0U) ? " (down)" : " (up)");
    Ex_Print((count == expect) ? "  OK\r\n" : "  FAILED\r\n");
    return (count == expect) ? 1U : 0U;
}

#endif /* EX_ENC_SIMULATE */

int main(void)
{
    uint32_t shown;
    uint8_t all_ok = 1U;

    Ex_Init();
    Ex_Print("\r\nTIM_Encoder: TIM3 x4 encoder on PA6 (A) / PA7 (B), 400 counts per turn\r\n");
#if EX_ENC_SIMULATE
    /* (A,B) = 00 before the counter runs: PA6 / PA7 idle high (pull-ups) until PA0 / PA1 become
     * outputs. With the counter already running that 11 -> 00 change (one pin after the other)
     * would count and every check would fail. */
    SimInit();
#endif
    EncoderInit();

#if EX_ENC_SIMULATE
    all_ok &= Step("25 cycles forward ", 25U, 1U, 100U);
    all_ok &= Step("10 cycles backward", 10U, 0U, 60U);
    all_ok &= Step("one turn forward  ", 100U, 1U, 60U);
#endif

    shown = ReadCount();
    for (;;)
    {
        uint32_t count = ReadCount();

        if (count != shown)
        {
            shown = count;
            Ex_Print("count ");
            Ex_PrintU32(shown);
            Ex_Print("\r\n");
        }
        if (all_ok != 0U)
        {
            Ex_LedToggle(); /* slow blink = self test OK */
        }
        else
        {
            Ex_Led(1U); /* steady on = self test failed */
        }
        Ex_DelayMs(500U);
    }
}
