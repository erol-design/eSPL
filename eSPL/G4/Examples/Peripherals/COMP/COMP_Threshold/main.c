/* SPDX-License-Identifier: MIT */
/* COMP_Threshold: COMP1 compares PA1 (Arduino A1, COMP1_INP) with a programmable threshold from
 * DAC3 channel 1 (internal, no pin) with 20 mV hysteresis. The comparator output drives PA6
 * (Arduino D12, AF8 = COMP1_OUT) directly in hardware (no CPU in the path) and raises EXTI line
 * 21 on both edges; the interrupt handler copies the level to LD2 and counts the edges, the main
 * loop prints every change. B1 steps the threshold through 25 % / 50 % / 75 % of VREF+.
 *
 * Threshold: DAC3 is a 12-bit DAC referenced to VREF+: code 1024 / 2048 / 3072 = 0.81 / 1.63 /
 * 2.44 V with VREF+ = 3.25 V (NUCLEO JP8 default, TL1431). DAC3 has no output buffer and no pin
 * (RM0440 22.3): DAC_MODE_INT_UNBUFFERED, it only feeds COMP / OPAMP inputs.
 *
 * Shows: the COMP caller duties: SYSCFG clock (COMP has no own clock bit), analog mode on the
 * input pin, alternate function on the output pin, COMP_Config with the comparator disabled
 * (INMSEL 4 = DAC3_CH1 for COMP1, RM0440 Table 200), the start-up wait after COMP_Enable
 * (comparator tSTART 5 us, DAC3 tWAKEUP; datasheet), EXTI line 21 (COMP1 output, RM0440 Table
 * 101) with both edges, stale pending bits cleared in EXTI and NVIC before NVIC_Enable (KSM-12),
 * NVIC COMP1_2_3_IRQn (shared with COMP2 / COMP3: the handler checks its own line); the handler
 * reads COMP_GetOutput to tell the edge direction (CCL-2 GPIO-06). A threshold change is a plain
 * DAC_WriteData (TEN1 = 0: DOR follows one clock later), the comparator stays enabled.
 * Hysteresis 20 mV (HYST 2) turns a slow or noisy crossing into one clean edge, not a burst.
 * Errata ES0431 2.6.1 (Rev Z / Y): comparator offset -20 .. +3 mV instead of the datasheet
 * value; budget it in the threshold. */
#include "ex_board.h"

#define COMP1_INP_PA1 0U      /* INPSEL 0 = PA1 (RM0440 Table 199) */
#define COMP1_INM_DAC3_CH1 4U /* INMSEL 4 = DAC3_CH1 for COMP1 (Table 200) */
#define COMP1_OUT_AF 8U       /* PA6 AF8 = COMP1_OUT (datasheet AF table) */
#define COMP1_EXTI_LINE 21U   /* RM0440 Table 101 */
#define HYST_20MV 2U          /* n x 10 mV */

static const uint16_t g_thresholds[3] = {1024U, 2048U, 3072U}; /* 25 / 50 / 75 % of VREF+ */

static volatile uint32_t g_edges;
static volatile uint8_t g_level; /* COMP1 output seen by the handler */

void COMP1_2_3_IRQHandler(void);

void COMP1_2_3_IRQHandler(void)
{
    uint8_t pending = 0U;
    uint8_t level = 0U;

    EX_CHECK(EXTI_GetPending(COMP1_EXTI_LINE, &pending));
    if (pending != 0U)
    {
        EX_CHECK(EXTI_ClearPending(COMP1_EXTI_LINE)); /* source flag first */
        EX_CHECK(COMP_GetOutput(COMP1, &level));      /* edge direction from the level */
        g_level = level;
        g_edges++;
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
    pin.pull = (uint32_t)GPIO_NO_PULL;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    GPIO_StructInit(&pin);
    pin.pins = 1UL << 6U; /* PA6: COMP1_OUT */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_HIGH;
    pin.pull = (uint32_t)GPIO_NO_PULL;
    pin.alternate = COMP1_OUT_AF;
    EX_CHECK(GPIO_Init(GPIOA, &pin));
}

static void ThresholdInit(void)
{
    DAC_ChannelConfigTypeDef cfg;
    uint8_t ready = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DAC3));
    EX_CHECK(DAC_SetHighFrequencyMode(DAC3, SystemCoreClock));
    cfg.trigger_enable = 0U; /* DOR follows DHR one clock after each write */
    cfg.trigger_sel = 0U;
    cfg.mode = DAC_MODE_INT_UNBUFFERED; /* the only mode of DAC3 */
    cfg.dma_enable = 0U;
    cfg.dma_underrun_irq = 0U;
    EX_CHECK(DAC_ChannelConfig(DAC3, DAC_CHANNEL_1, &cfg));
    EX_CHECK(DAC_Enable(DAC3, DAC_CHANNEL_1));
    EX_WAIT_FLAG(DAC_Ready(DAC3, DAC_CHANNEL_1, &ready), ready, 5U);
}

static void SetThreshold(uint32_t index)
{
    uint32_t code = g_thresholds[index];

    EX_CHECK(DAC_WriteData(DAC3, DAC_CHANNEL_1, DAC_ALIGN_12R, code));
    Ex_Print("threshold: DAC3 code ");
    Ex_PrintU32(code);
    Ex_Print(" = ");
    Ex_PrintU32((code * 100U) / 4096U);
    Ex_Print(" % of VREF+\r\n");
}

int main(void)
{
    COMP_ConfigTypeDef cfg;
    uint32_t shown = 0U;
    uint32_t index = 1U; /* start at 50 % */
    uint8_t level = 0U;
    uint8_t was_pressed = 0U;

    Ex_Init();
    Ex_Print("\r\nCOMP_Threshold: PA1 vs DAC3_CH1, output on PA6, EXTI 21\r\n");
    PinsInit();
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SYSCFG)); /* clocks COMP (and OPAMP, VREFBUF) */
    ThresholdInit();
    SetThreshold(index);

    cfg.inp_sel = COMP1_INP_PA1;
    cfg.inm_sel = COMP1_INM_DAC3_CH1;
    cfg.hysteresis = HYST_20MV;
    cfg.polarity = COMP_POL_NON_INVERTED; /* output high when PA1 > threshold */
    cfg.blanking = COMP_BLANK_NONE;
    EX_CHECK(COMP_Config(COMP1, &cfg));
    EX_CHECK(COMP_Enable(COMP1));
    Ex_DelayMs(1U); /* comparator tSTART 5 us max (datasheet) */

    EX_CHECK(EXTI_LineConfig(COMP1_EXTI_LINE, EXTI_TRIGGER_BOTH, EXTI_MODE_INTERRUPT));
    EX_CHECK(EXTI_ClearPending(COMP1_EXTI_LINE)); /* an edge latched during start-up */
    EX_CHECK(COMP_GetOutput(COMP1, &level));      /* before the IRQ is enabled */
    g_level = level;
    Ex_Led(level);
    Ex_Print((level != 0U) ? "start: PA1 above threshold\r\n" : "start: PA1 below threshold\r\n");
    EX_CHECK(NVIC_SetIrqPriority(COMP1_2_3_IRQn, 1U, 0U));
    EX_CHECK(NVIC_ClearPending(COMP1_2_3_IRQn)); /* KSM-12 */
    EX_CHECK(NVIC_Enable(COMP1_2_3_IRQn));

    for (;;)
    {
        uint32_t edges = g_edges;
        uint8_t pressed = Ex_ButtonPressed();

        if (edges != shown)
        {
            shown = edges;
            level = g_level; /* COMP1 is read only in the handler from now on (serialized) */
            Ex_Print((level != 0U) ? "PA1 above" : "PA1 below");
            Ex_Print(" threshold, edges ");
            Ex_PrintU32(edges);
            Ex_Print("\r\n");
        }
        if ((pressed != 0U) && (was_pressed == 0U))
        {
            index = (index + 1U) % 3U;
            SetThreshold(index); /* DAC3 is not touched by the handler */
        }
        was_pressed = pressed;
        Ex_DelayMs(20U); /* button debounce and print pacing */
    }
}
