/* SPDX-License-Identifier: MIT */
/* DAC_WaveGeneration: the DAC's own wave generators, no table and no DMA. PA4 (DAC1 OUT1,
 * Arduino A2) outputs a full-scale triangle; the user button B1 steps through
 * triangle -> noise (LFSR) -> sawtooth (G4 sawtooth generator) -> triangle ...
 *
 * Timing: HCLK = PCLK1 = 16 MHz (HSI16).
 *   TIM6: PSC 0, ARR 194 -> TRGO at 82.05 kHz (wave clock / sawtooth increment trigger).
 *   TIM7: PSC 15, ARR 49999 -> TRGO at 20 Hz (sawtooth reset trigger).
 *   Triangle: MAMP 11 = amplitude 4095, 4095 steps up + 4095 down per period:
 *             82051 / 8190 = 10.0 Hz, 0 .. VREF+.
 *   Noise:    MAMP 11 = all 12 LFSR bits, a new pseudo-random code 0..4095 per trigger.
 *   Sawtooth: start value STRSTDATA 0, direction up, increment STINCDATA 0x0010 = 1.0 LSB
 *             (12.4 fixed point) per TIM6 trigger; TIM7 resets the counter every 50 ms. 82051 /
 *             20 = 4102 increments per period: the ramp reaches 4095 after 49.9 ms and saturates
 *             (counter limit 0xFFFF, RM0440 22.4.11) for the last 7 steps: a 20 Hz ramp 0 .. VREF+.
 *
 * DRIVER GAP: stm32g4_dac.h has no wave generation API (WAVEx/MAMPx, DAC_STRx, DAC_STMODR) and
 * DAC_ChannelConfig forces WAVEx = 0, MAMPx = 0. This example therefore writes DAC1->CR
 * (WAVE1, MAMP1), DAC1->STR1 and DAC1->STMODR (channel 1 fields only) directly, always after
 * DAC_ChannelConfig and with the channel disabled (RM0440 22.4.10: MAMPx must be set before the
 * DAC is enabled; TSELx cannot change while ENx = 1).
 *
 * Shows: wave generation needs the trigger enabled (TEN1 = 1; WAVE1 is used only with TEN1 = 1,
 * RM0440 22.7.1); a mode change is: timers off (DAC_Disable caller duty: stop the trigger source
 * first) -> DAC_Disable -> DAC_ChannelConfig (TSEL1) -> direct wave registers -> DHR base 0 ->
 * DAC_Enable -> DAC_Ready (bounded) -> timers on. The triangle and noise generators add their
 * counter to DHR1 (0 here, so the wave starts at 0 V); the sawtooth generator writes DHR1 itself.
 * Sawtooth triggers: STINCTRIGSEL1 = 7 (dac_inc_ch1_trg7 = TIM6_TRGO), STRSTTRIGSEL1 = 2
 * (dac_ch1_trg2 = TIM7_TRGO, same mapping as TSEL1, RM0440 Table 186); TSEL1 is set to the reset
 * trigger as well (the RM gives no rule for TSEL1 in sawtooth mode; this matches STRSTTRIGSEL1,
 * as ST's G4 HAL does: HAL_DAC_ConfigChannel writes DAC_Trigger to TSELx and STRSTTRIGSELx).
 * Output buffer off (DAC_MODE_EXT_UNBUFFERED): only the unbuffered output swings 0 .. VREF+ (the
 * buffered one is limited to 0.2 V .. VREF+ - 0.2 V); it needs a high-impedance load such as a
 * scope probe (output impedance about 10 kOhm). Channel 2 (PA5) is not used: PA5 is LD2. */
#include "ex_board.h"

#define DAC_TSEL_TIM7_TRGO 2U   /* RM0440 Table 186: dac_ch1_trg2 */
#define DAC_TSEL_TIM6_TRGO 7U   /* dac_ch1_trg7 */
#define DAC_INCSEL_TIM6_TRGO 7U /* dac_inc_ch1_trg7 */
#define AMPLITUDE_MAX 11U       /* MAMP 1011: 4095 / 12 LFSR bits */
#define WAVE_NOISE 1U           /* WAVE1 codes, RM0440 22.7.1 */
#define WAVE_TRIANGLE 2U
#define WAVE_SAWTOOTH 3U
#define SAW_STEP_1_LSB 0x0010U /* STINCDATA, 12.4 fixed point */

static void TimersRun(uint8_t run, uint32_t wave)
{
    EX_CHECK(TIM_Enable(TIM6, run));
    EX_CHECK(TIM_Enable(TIM7, ((run != 0U) && (wave == WAVE_SAWTOOTH)) ? 1U : 0U));
}

/* Direct register access (driver gap, see header): channel 1 wave fields, channel disabled. */
static void WaveRegisters(uint32_t wave)
{
    uint32_t cr = DAC1->CR & ~(DAC_CR_WAVE1_Msk | DAC_CR_MAMP1_Msk);

    cr |= wave << DAC_CR_WAVE1_Pos;
    if (wave != WAVE_SAWTOOTH)
    {
        cr |= (uint32_t)AMPLITUDE_MAX << DAC_CR_MAMP1_Pos;
    }
    else
    {
        DAC1->STR1 = ((uint32_t)SAW_STEP_1_LSB << DAC_STR1_STINCDATA1_Pos) | DAC_STR1_STDIR1 |
                     (0UL << DAC_STR1_STRSTDATA1_Pos); /* up from code 0 */
        DAC1->STMODR =
            (DAC1->STMODR & ~(DAC_STMODR_STRSTTRIGSEL1_Msk | DAC_STMODR_STINCTRIGSEL1_Msk)) |
            ((uint32_t)DAC_TSEL_TIM7_TRGO << DAC_STMODR_STRSTTRIGSEL1_Pos) |
            ((uint32_t)DAC_INCSEL_TIM6_TRGO << DAC_STMODR_STINCTRIGSEL1_Pos);
    }
    DAC1->CR = cr;
}

static void SelectWave(uint32_t wave)
{
    DAC_ChannelConfigTypeDef cfg;
    uint8_t ready = 0U;

    TimersRun(0U, wave); /* trigger sources stopped before DAC_Disable */
    EX_CHECK(DAC_Disable(DAC1, DAC_CHANNEL_1));
    cfg.trigger_enable = 1U; /* required by every wave generator */
    cfg.trigger_sel = (wave == WAVE_SAWTOOTH) ? DAC_TSEL_TIM7_TRGO : DAC_TSEL_TIM6_TRGO;
    cfg.mode = DAC_MODE_EXT_UNBUFFERED; /* full 0 .. VREF+ swing, high-impedance load only */
    cfg.dma_enable = 0U;
    cfg.dma_underrun_irq = 0U;
    EX_CHECK(DAC_ChannelConfig(DAC1, DAC_CHANNEL_1, &cfg)); /* clears WAVE1 / MAMP1 */
    WaveRegisters(wave);
    EX_CHECK(DAC_WriteData(DAC1, DAC_CHANNEL_1, DAC_ALIGN_12R, 0U)); /* base level 0 */
    EX_CHECK(DAC_Enable(DAC1, DAC_CHANNEL_1));
    EX_WAIT_FLAG(DAC_Ready(DAC1, DAC_CHANNEL_1, &ready), ready, 5U); /* tWAKEUP */
    TimersRun(1U, wave);
    if (wave == WAVE_TRIANGLE)
    {
        Ex_Print("wave: triangle 10 Hz, 0 .. VREF+\r\n");
    }
    else if (wave == WAVE_NOISE)
    {
        Ex_Print("wave: noise, 12-bit LFSR at 82 kHz\r\n");
    }
    else
    {
        Ex_Print("wave: sawtooth 20 Hz, 0 .. VREF+ (TIM6 increments, TIM7 resets)\r\n");
    }
}

static void TimerInit(TIM_TypeDef *tim, uint32_t prescaler, uint32_t period)
{
    TIM_BaseInitTypeDef base;

    base.prescaler = prescaler;
    base.period = period;
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(tim, &base));
    EX_CHECK(TIM_SetMasterTrigger(tim, (uint32_t)TIM_TRGO_UPDATE));
    EX_CHECK(TIM_GenerateUpdate(tim)); /* loads PSC; DAC still disabled */
    EX_CHECK(TIM_ClearUpdate(tim));
}

int main(void)
{
    GPIO_InitTypeDef pin;
    uint32_t wave = WAVE_TRIANGLE;
    uint8_t was_pressed = 0U;

    Ex_Init();
    Ex_Print("\r\nDAC_WaveGeneration: PA4, B1 = triangle / noise / sawtooth\r\n");

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 4U;
    pin.mode = (uint32_t)GPIO_MODE_ANALOG; /* before DAC_Enable (CCL-2 ANL-08) */
    pin.pull = (uint32_t)GPIO_NO_PULL;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM6));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM7));
    TimerInit(TIM6, 0U, 194U);    /* 16 MHz / 195 = 82.05 kHz */
    TimerInit(TIM7, 15U, 49999U); /* 1 MHz / 50000 = 20 Hz */

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DAC1));
    EX_CHECK(DAC_SetHighFrequencyMode(DAC1, SystemCoreClock));
    SelectWave(wave); /* also starts the timers */

    for (;;)
    {
        uint8_t pressed = Ex_ButtonPressed();

        if ((pressed != 0U) && (was_pressed == 0U))
        {
            if (wave == WAVE_TRIANGLE)
            {
                wave = WAVE_NOISE;
            }
            else if (wave == WAVE_NOISE)
            {
                wave = WAVE_SAWTOOTH;
            }
            else
            {
                wave = WAVE_TRIANGLE;
            }
            SelectWave(wave);
            Ex_LedToggle();
        }
        was_pressed = pressed;
        Ex_DelayMs(20U); /* also debounces the button */
    }
}
