/* SPDX-License-Identifier: MIT */
/* DAC_DmaSine: a 1 kHz sine wave on PA4 (DAC1 OUT1, Arduino A2). A 32-sample table in flash is
 * sent to the DAC by DMA1 channel 1 in circular mode; every TIM6 update event (TRGO) moves one
 * sample to the output. After the start-up the CPU only checks once a second for a DMA underrun.
 *
 * Timing: HCLK = PCLK1 = 16 MHz (HSI16), TIM6 clock 16 MHz, PSC 0, ARR 499 -> TRGO at 32 kHz;
 * 32 samples per period -> 1000 Hz. Amplitude: codes 298..3798 around 2048; with VREF+ = 3.25 V
 * (NUCLEO JP8 default, TL1431) that is 0.24 .. 3.01 V, inside the buffered output range
 * 0.2 V .. VREF+ - 0.2 V (datasheet VDAC_OUT, buffer ON), where the buffer is linear.
 *
 * Shows: DAC trigger TSEL1 = 7 (dac_ch1_trg7 = TIM6_TRGO, RM0440 Table 186) with DMAEN1 = 1:
 * each trigger asks the DMA for the next sample (DMAMUX request 6 = DAC1_CH1, RM0440 Table 93);
 * 16-bit table written to the 32-bit DHR12R1 register (the DMA zero-extends); the order "DMA
 * channel and DMAMUX request first, then DAC_ChannelConfig with dma_enable" (caller duty);
 * DAC_SetHighFrequencyMode from the real HCLK with the channels disabled; PA4 in analog mode
 * before DAC_Enable (CCL-2 ANL-08) and DAC_Ready polled with a bound; TIM_GenerateUpdate while
 * the DAC is still disabled so its TRGO does not consume a sample; the DMA underrun flag
 * (DAC_UnderrunFlag) and DMA TE are checked and stay fatal (RM0440 22.4.8: after an underrun the
 * channel keeps converting old data; the recovery is a full re-initialisation, not a retry). */
#include "ex_board.h"

#define DMAMUX_REQ_DAC1_CH1 6U /* RM0440 Table 93 */
#define DAC_TSEL_TIM6_TRGO 7U  /* RM0440 Table 186: dac_ch1_trg7 */
#define SAMPLES 32U
#define DMA_FLAG_TE 0x8U

static const uint16_t g_sine[SAMPLES] = {
    2048U, 2389U, 2718U, 3020U, 3285U, 3503U, 3665U, 3764U, 3798U, 3764U, 3665U,
    3503U, 3285U, 3020U, 2718U, 2389U, 2048U, 1707U, 1378U, 1076U, 811U,  593U,
    431U,  332U,  298U,  332U,  431U,  593U,  811U,  1076U, 1378U, 1707U}; /* 2048 + 1750 sin */

static void TimerInit(void)
{
    TIM_BaseInitTypeDef base;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_TIM6));
    base.prescaler = 0U;
    base.period = 499U; /* 16 MHz / 500 = 32 kHz */
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(TIM6, &base));
    EX_CHECK(TIM_SetMasterTrigger(TIM6, (uint32_t)TIM_TRGO_UPDATE));
    EX_CHECK(TIM_GenerateUpdate(TIM6)); /* DAC still disabled: this TRGO is ignored */
    EX_CHECK(TIM_ClearUpdate(TIM6));
}

static void DmaInit(void)
{
    DMA_InitTypeDef cfg;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMAMUX1));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DMA1));
    cfg.peripheral_address = (uint32_t)&DAC1->DHR12R1;
    cfg.memory_address = (uint32_t)&g_sine[0];
    cfg.direction = 1U; /* memory -> peripheral */
    cfg.count = (uint16_t)SAMPLES;
    cfg.peripheral_width = 2U; /* 32-bit register access */
    cfg.memory_width = 1U;     /* 16-bit table */
    cfg.peripheral_increment = 0U;
    cfg.memory_increment = 1U;
    cfg.circular = 1U;
    cfg.priority = 3U; /* a late sample would distort the wave */
    EX_CHECK(DMAMUX_SetRequest(DMA1_Channel1, DMAMUX_REQ_DAC1_CH1));
    EX_CHECK(DMA_Init(DMA1_Channel1, &cfg));
    EX_CHECK(DMA_Enable(DMA1_Channel1, 1U));
}

static void DacInit(void)
{
    GPIO_InitTypeDef pin;
    DAC_ChannelConfigTypeDef cfg;
    uint8_t ready = 0U;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 4U;
    pin.mode = (uint32_t)GPIO_MODE_ANALOG; /* before DAC_Enable: no second driver on PA4 */
    pin.pull = (uint32_t)GPIO_NO_PULL;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DAC1));
    EX_CHECK(DAC_SetHighFrequencyMode(DAC1, SystemCoreClock)); /* 16 MHz -> HFSEL 00 */
    cfg.trigger_enable = 1U;
    cfg.trigger_sel = DAC_TSEL_TIM6_TRGO;
    cfg.mode = DAC_MODE_EXT_BUFFERED;
    cfg.dma_enable = 1U;
    cfg.dma_underrun_irq = 0U; /* polled below */
    EX_CHECK(DAC_ChannelConfig(DAC1, DAC_CHANNEL_1, &cfg));
    EX_CHECK(DAC_Enable(DAC1, DAC_CHANNEL_1));
    EX_WAIT_FLAG(DAC_Ready(DAC1, DAC_CHANNEL_1, &ready), ready, 5U); /* tWAKEUP */
}

int main(void)
{
    uint32_t seconds = 0U;

    Ex_Init();
    Ex_Print("\r\nDAC_DmaSine: 1000 Hz sine on PA4, 32 samples, TIM6 TRGO 32 kHz, DMA\r\n");
    TimerInit();
    DmaInit();
    DacInit();
    EX_CHECK(TIM_Enable(TIM6, 1U)); /* the wave starts with the first TRGO */

    for (;;)
    {
        uint8_t underrun = 0U;
        uint8_t flags = 0U;

        Ex_DelayMs(1000U);
        EX_CHECK(DAC_UnderrunFlag(DAC1, DAC_CHANNEL_1, &underrun));
        EX_CHECK(DMA_Flags(DMA1_Channel1, &flags));
        if ((underrun != 0U) || ((flags & DMA_FLAG_TE) != 0U))
        {
            Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__); /* sample not delivered in time */
        }
        seconds++;
        Ex_Print("running ");
        Ex_PrintU32(seconds);
        Ex_Print(" s, no underrun\r\n");
        Ex_LedToggle();
    }
}
