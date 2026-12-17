/* SPDX-License-Identifier: MIT */
/* DAC_DmaSine: a 1 kHz sine wave on PA4 (DAC1 OUT1, Arduino A2). A 32-sample table in flash is
 * sent to the DAC by DMA1 channel 1 in circular mode; every TIM6 update event (TRGO) moves one
 * sample to the output. The CPU does nothing after the start-up but watch for a DMA underrun.
 *
 * Timing: TIM6 clock 16 MHz, PSC 0, ARR 499 -> TRGO at 32 kHz; 32 samples per period -> 1000 Hz.
 * Amplitude: codes 298..3798 around 2048 = 0.24 .. 3.06 V at VDDA = VREF+ = 3.3 V: inside the
 * buffered output range 0.2 V .. VREF+ - 0.2 V (datasheet VDAC_OUT, buffer ON), where the buffer
 * is linear.
 *
 * Shows: DAC trigger TSEL = 5 (TIM6_TRGO, RM0444 Table 85) with DMAENx = 1: each trigger asks the
 * DMA for the next sample (DMAMUX request 8 = DAC1 channel 1, RM0444 Table 55); 16-bit table
 * written to the 32-bit DHR12R1 register (DMA zero-extends); the DMA channel is running before
 * the DAC and the timer; TIM_GenerateUpdate is done while the DAC is still disabled so its TRGO
 * does not consume a sample; DMA underrun (DAC_UnderrunFlag) is checked and stays fatal; no
 * software trigger mixed with the hardware trigger (ES0548 2.7.2). */
#include "ex_board.h"

#if SPL_G0_HAS_DAC && defined(TIM6)

#define DMAMUX_REQ_DAC1_CH1 8U /* RM0444 Table 55 */
#define DAC_TSEL_TIM6 5U       /* RM0444 Table 85: dac_ch1_trg5 = TIM6_TRGO */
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
    base.period = 499U;
    base.auto_reload_preload = 0U;
    EX_CHECK(TIM_BaseInit(TIM6, &base));
    EX_CHECK(TIM_SetMasterTrigger(TIM6, (uint32_t)TIM_TRGO_UPDATE));
    EX_CHECK(TIM_GenerateUpdate(TIM6));
    EX_CHECK(TIM_ClearUpdate(TIM6));
}

static void DmaInit(void)
{
    DMA_InitTypeDef cfg;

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
    EX_CHECK(DMA_Init(DMA1_Channel1, &cfg));
    EX_CHECK(DMAMUX_SetRequest(DMA1_Channel1, DMAMUX_REQ_DAC1_CH1));
    EX_CHECK(DMA_Enable(DMA1_Channel1, 1U));
}

static void DacInit(void)
{
    GPIO_InitTypeDef pin;
    DAC_ChannelConfigTypeDef cfg = {0};

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 4U;
    pin.mode = (uint32_t)GPIO_MODE_ANALOG;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_DAC1));
    cfg.trigger_enable = 1U;
    cfg.trigger_sel = DAC_TSEL_TIM6;
    cfg.mode = DAC_MODE_EXT_BUFFERED;
    cfg.dma_enable = 1U;
    cfg.dma_underrun_irq = 0U; /* polled below */
    EX_CHECK(DAC_ChannelConfig(DAC1, DAC_CHANNEL_1, &cfg));
    EX_CHECK(DAC_Enable(DAC1, DAC_CHANNEL_1));
    Ex_DelayMs(1U); /* tWAKEUP 7.5 us, no ready flag */
}

int main(void)
{
    uint32_t seconds = 0U;

    Ex_Init();
    Ex_Print("\r\nDAC_DmaSine: 1000 Hz sine on PA4, 32 samples, TIM6 TRGO 32 kHz, DMA\r\n");
    TimerInit();
    DmaInit();
    DacInit();
    EX_CHECK(TIM_Enable(TIM6, 1U));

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

#else /* no DAC or no TIM6 on this SKU */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nDAC_DmaSine: needs a SKU with DAC and TIM6\r\n");
    for (;;)
    {
    }
}

#endif
