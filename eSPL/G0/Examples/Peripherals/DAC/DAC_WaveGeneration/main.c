/* SPDX-License-Identifier: MIT */
/* DAC_WaveGeneration: the DAC's own wave generator, no table and no DMA. PA4 (DAC1 OUT1, Arduino
 * A2) outputs a full-scale triangle wave; the user button switches between the triangle and
 * pseudo-random noise (LFSR). TIM6 TRGO clocks the generator.
 *
 * Timing: TIM6 clock 16 MHz, PSC 0, ARR 194 -> TRGO at 82.05 kHz. Triangle amplitude code 11 =
 * 4095 steps up and 4095 down per period: 82051 / 8190 = 10.0 Hz, 0 .. VDDA. Noise amplitude code
 * 11 = 12 LFSR bits: a new random code 0..4095 at every trigger (white noise up to ~41 kHz).
 *
 * Shows: wave generation needs the trigger enabled (TENx = 1, otherwise DAC_WaveConfig returns
 * STATE); DAC_ChannelConfig forces WAVE = 0, so DAC_WaveConfig comes after it; both require the
 * channel disabled, so a mode change is TIM6 off (DAC_Disable caller duty: stop the trigger
 * source first) -> DAC_Disable -> DAC_WaveConfig -> DAC_Enable -> tWAKEUP -> TIM6 on;
 * the generator adds its counter to DHR (written 0 here: the wave starts at 0 V). Output buffer
 * off (DAC_MODE_EXT_UNBUFFERED): only the unbuffered output swings 0 .. VREF+ (the buffered one
 * is limited to 0.2 V .. VREF+ - 0.2 V, datasheet VDAC_OUT); it needs a high-impedance load such
 * as a scope probe. Channel 2 (PA5) is not used: PA5 is the board LED. */
#include "ex_board.h"

#if SPL_G0_HAS_DAC && defined(TIM6)

#define DAC_TSEL_TIM6 5U /* RM0444 Table 85: dac_ch1_trg5 = TIM6_TRGO */
#define AMPLITUDE_MAX 11U

static void SelectWave(uint32_t wave)
{
    EX_CHECK(TIM_Enable(TIM6, 0U)); /* trigger source stopped before DAC_Disable */
    EX_CHECK(DAC_Disable(DAC1, DAC_CHANNEL_1));
    EX_CHECK(DAC_WaveConfig(DAC1, DAC_CHANNEL_1, wave, AMPLITUDE_MAX));
    EX_CHECK(DAC_Enable(DAC1, DAC_CHANNEL_1));
    Ex_DelayMs(1U); /* tWAKEUP 5 us, no ready flag */
    EX_CHECK(TIM_Enable(TIM6, 1U));
    Ex_Print((wave == DAC_WAVE_TRIANGLE) ? "wave: triangle 10 Hz, 0 .. VDDA\r\n"
                                         : "wave: noise, 12-bit LFSR at 82 kHz\r\n");
}

int main(void)
{
    GPIO_InitTypeDef pin;
    DAC_ChannelConfigTypeDef cfg = {0};
    TIM_BaseInitTypeDef base;
    uint32_t wave = DAC_WAVE_TRIANGLE;
    uint8_t was_pressed = 0U;

    Ex_Init();
    Ex_Print("\r\nDAC_WaveGeneration: PA4, button = triangle / noise\r\n");

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 4U;
    pin.mode = (uint32_t)GPIO_MODE_ANALOG;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM6));
    base.prescaler = 0U;
    base.period = 194U;
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(TIM6, &base));
    EX_CHECK(TIM_SetMasterTrigger(TIM6, (uint32_t)TIM_TRGO_UPDATE));
    EX_CHECK(TIM_GenerateUpdate(TIM6));
    EX_CHECK(TIM_ClearUpdate(TIM6));

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DAC1));
    cfg.trigger_enable = 1U; /* required by the wave generator */
    cfg.trigger_sel = DAC_TSEL_TIM6;
    cfg.mode = DAC_MODE_EXT_UNBUFFERED; /* full 0 .. VREF+ swing, high-impedance load only */
    cfg.dma_enable = 0U;
    cfg.dma_underrun_irq = 0U;
    EX_CHECK(DAC_ChannelConfig(DAC1, DAC_CHANNEL_1, &cfg));
    EX_CHECK(DAC_WriteData(DAC1, DAC_CHANNEL_1, DAC_ALIGN_12R, 0U)); /* base level 0 */
    SelectWave(wave);                                                /* also starts TIM6 */

    for (;;)
    {
        uint8_t pressed = Ex_ButtonPressed();

        if ((pressed != 0U) && (was_pressed == 0U))
        {
            wave = (wave == DAC_WAVE_TRIANGLE) ? DAC_WAVE_NOISE : DAC_WAVE_TRIANGLE;
            SelectWave(wave);
            Ex_LedToggle();
        }
        was_pressed = pressed;
        Ex_DelayMs(20U); /* also debounces the button */
    }
}

#else /* no DAC or no TIM6 on this SKU */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nDAC_WaveGeneration: needs a SKU with DAC and TIM6\r\n");
    for (;;)
    {
    }
}

#endif
