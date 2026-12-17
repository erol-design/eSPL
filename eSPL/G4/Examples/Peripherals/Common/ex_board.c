/* SPDX-License-Identifier: MIT */
/* Board helpers for the peripheral examples; see ex_board.h. */
#include "ex_board.h"

/* Per-character bound of the console wait, counted in loop passes (one USART_TryWrite call
 * each) so that it also works with interrupts off: several milliseconds at 170 MHz, tens of
 * milliseconds at 16 MHz, always far more than one frame (87 us at 115200 bit/s). */
#define EX_CONSOLE_SPIN 20000UL

volatile SPL_Status g_ex_fatal_status = SPL_OK;
volatile uint32_t g_ex_fatal_line;
static volatile uint32_t g_ex_tick_ms;
static uint8_t g_ex_console_ready;
static uint8_t g_ex_led;

void SysTick_Handler(void);

void SysTick_Handler(void)
{
    g_ex_tick_ms++;
}

uint32_t Ex_Millis(void)
{
    return g_ex_tick_ms;
}

uint8_t Ex_Expired(uint32_t start, uint32_t ms)
{
    return ((uint32_t)(g_ex_tick_ms - start) >= ms) ? 1U : 0U;
}

void Ex_DelayMs(uint32_t ms)
{
    uint32_t start = g_ex_tick_ms;

    /* The first tick can come right after the start (a partial period): wait for ms + 1 ticks,
     * so that at least ms full milliseconds pass. Callers use it as a minimum start-up wait
     * (ADC regulator, DAC, COMP, OPAMP, ...); a shorter wait than asked would be a silent fault. */
    while (Ex_Expired(start, ms + 1U) == 0U)
    {
    }
}

void Ex_TickStart(uint32_t hclk_hz)
{
    /* CMSIS: returns 1 when the reload value does not fit the 24-bit counter. */
    if (SysTick_Config(hclk_hz / 1000U) != 0U)
    {
        Ex_Fatal(SPL_ERR_PARAM, (uint32_t)__LINE__);
    }
}

void Ex_Fatal(SPL_Status status, uint32_t line)
{
    g_ex_fatal_status = status;
    g_ex_fatal_line = line;
    if (g_ex_console_ready != 0U)
    {
        Ex_Print("\r\nFATAL status ");
        Ex_PrintU32((uint32_t)status);
        Ex_Print(" at line ");
        Ex_PrintU32(line);
        Ex_Print("\r\n");
    }
    __disable_irq();
    for (;;)
    {
    }
}

void Ex_CheckLine(SPL_Status status, uint32_t line)
{
    if (status != SPL_OK)
    {
        Ex_Fatal(status, line);
    }
}

void Ex_Led(uint8_t on)
{
    g_ex_led = (on != 0U) ? 1U : 0U;
    EX_CHECK(GPIO_Write(EX_LED_PORT, (uint16_t)(1U << EX_LED_PIN), g_ex_led));
}

void Ex_LedToggle(void)
{
    Ex_Led((uint8_t)(g_ex_led ^ 1U));
}

uint8_t Ex_ButtonPressed(void)
{
    uint16_t value = 0U;

    EX_CHECK(GPIO_Read(EX_BUTTON_PORT, (uint16_t)(1U << EX_BUTTON_PIN), &value));
    if (EX_BUTTON_ACTIVE_HIGH != 0U)
    {
        return (value != 0U) ? 1U : 0U;
    }
    return (value == 0U) ? 1U : 0U;
}

static void Ex_ConsoleInit(void)
{
    GPIO_InitTypeDef pin;
    USART_InitExTypeDef cfg;
    uint8_t tx_ready = 0U;
    uint8_t rx_ready = 0U;
    uint32_t start;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 2U; /* PA2 TX */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.alternate = EX_CONSOLE_AF;
    EX_CHECK(GPIO_Init(GPIOA, &pin));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << 3U; /* PA3 RX */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.pull = (uint32_t)GPIO_PULL_UP; /* RX idles high also without the ST-LINK */
    pin.alternate = EX_CONSOLE_AF;
    EX_CHECK(GPIO_Init(GPIOA, &pin));

    /* Kernel clock HSI16 (on after reset): the console keeps its baud rate through every
     * system clock change of the examples. */
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_LPUART1, RCC_KCLK_HSI16));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_LPUART1));

    cfg.kernel_hz = RCC_HSI16_HZ;
    cfg.baudrate = EX_CONSOLE_BAUD;
    cfg.word_length = USART_WORDLENGTH_8B;
    cfg.parity = USART_PARITY_NONE;
    cfg.stop_bits = USART_STOPBITS_1;
    cfg.oversampling = USART_OVERSAMPLING_16;
    cfg.prescaler = USART_PRESC_DIV1;
    cfg.direction = USART_DIR_TX | USART_DIR_RX;
    cfg.flow_control = USART_FLOW_NONE;
    cfg.options = 0U;
    EX_CHECK(USART_InitEx(EX_CONSOLE, &cfg));
    EX_CHECK(USART_Enable(EX_CONSOLE));

    /* Transmitter / receiver enable acknowledge (TEACK / REACK), bounded. */
    start = Ex_Millis();
    EX_CHECK(USART_Ready(EX_CONSOLE, &tx_ready, &rx_ready));
    while ((tx_ready == 0U) || (rx_ready == 0U))
    {
        if (Ex_Expired(start, 10U) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        EX_CHECK(USART_Ready(EX_CONSOLE, &tx_ready, &rx_ready));
    }
    g_ex_console_ready = 1U;
}

void Ex_Init(void)
{
    GPIO_InitTypeDef pin;

    Ex_TickStart(SystemCoreClock);

    /* Caller duty of the GPIO driver: the port clock before GPIO_Init. */
    EX_CHECK(RCC_GpioClockEnable(EX_LED_PORT));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << EX_LED_PIN;
    pin.mode = (uint32_t)GPIO_MODE_OUTPUT;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.initial_level = 0U; /* written before MODER: no glitch on the pin */
    EX_CHECK(GPIO_Init(EX_LED_PORT, &pin));

    EX_CHECK(RCC_GpioClockEnable(EX_BUTTON_PORT));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << EX_BUTTON_PIN;
    pin.mode = (uint32_t)GPIO_MODE_INPUT;
    pin.pull = (uint32_t)GPIO_NO_PULL; /* the board has the pull resistor */
    EX_CHECK(GPIO_Init(EX_BUTTON_PORT, &pin));

    Ex_ConsoleInit();
}

void Ex_SystemClock170MHz(void)
{
    RCC_PllConfigTypeDef pll;
    RCC_SysclkTypeDef source = RCC_SYSCLK_HSI16;
    uint32_t ws = 0U;
    uint32_t start;
    uint8_t ready = 0U;

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_PWR));
    /* AHB /2 before the boost and the switch: HCLK never jumps by more than a factor of two
     * (RM0440 6.1.5). The tick follows every HCLK change. */
    EX_CHECK(RCC_SetAhbPrescaler(2U));
    Ex_TickStart(RCC_HSI16_HZ / 2UL);

    EX_CHECK(PWR_StartVoltageScaling(PWR_RANGE1_BOOST));
    EX_WAIT_FLAG(PWR_GetVoltageScalingStatus(&ready), ready, 100U);

    /* Wait states for the final HCLK before the clock rises. */
    EX_CHECK(FLASH_CalcLatency(EX_SYSCLK_170MHZ, FLASH_RANGE1_BOOST, &ws));
    EX_CHECK(FLASH_SetLatency(ws));
    EX_CHECK(FLASH_ConfigAccelerator(1U, 1U, 1U)); /* prefetch, I-cache, D-cache */

    EX_CHECK(RCC_SetHseBypass(0U)); /* crystal, not an external clock input */
    EX_CHECK(RCC_StartOsc(RCC_OSC_HSE));
    EX_WAIT_FLAG(RCC_GetOscReady(RCC_OSC_HSE, &ready), ready, 200U); /* no crystal: stops */

    pll.source = RCC_PLLSRC_HSE;
    pll.m = 6U;  /* 24 MHz / 6 = 4 MHz VCO input */
    pll.n = 85U; /* 340 MHz VCO */
    pll.p = 2U;
    pll.q = 2U;
    pll.r = 2U; /* 170 MHz */
    pll.p_enable = 0U;
    pll.q_enable = 0U;
    pll.r_enable = 1U;
    pll.reserved = 0U;
    EX_CHECK(RCC_ConfigPll(&pll, EX_HSE_HZ));
    EX_CHECK(RCC_EnablePll());
    EX_WAIT_FLAG(RCC_GetPllReady(&ready), ready, 10U);

    EX_CHECK(RCC_SetSysclkSource(RCC_SYSCLK_PLL));
    start = Ex_Millis();
    EX_CHECK(RCC_GetSysclkSource(&source));
    while (source != RCC_SYSCLK_PLL)
    {
        if (Ex_Expired(start, 10U) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        EX_CHECK(RCC_GetSysclkSource(&source));
    }
    Ex_TickStart(EX_SYSCLK_170MHZ / 2UL);
    Ex_DelayMs(1U); /* >= 1 us at 85 MHz before HCLK = 170 MHz */

    EX_CHECK(RCC_SetAhbPrescaler(1U));
    EX_CHECK(RCC_SetApbPrescalers(1U, 1U));
    SystemCoreClock = EX_SYSCLK_170MHZ;
    Ex_TickStart(EX_SYSCLK_170MHZ);
}

static void Ex_PutChar(uint8_t c)
{
    uint32_t spin = 0U;
    SPL_Status status = USART_TryWrite(EX_CONSOLE, c);

    /* WOULD_BLOCK: TX register still full; it empties within one frame. */
    while ((status == SPL_WOULD_BLOCK) && (spin < EX_CONSOLE_SPIN))
    {
        spin++;
        status = USART_TryWrite(EX_CONSOLE, c);
    }
    if (status != SPL_OK)
    {
        g_ex_console_ready = 0U; /* do not print from Ex_Fatal through a broken console */
        Ex_Fatal((status == SPL_WOULD_BLOCK) ? SPL_ERR_TIMEOUT : status, (uint32_t)__LINE__);
    }
}

void Ex_Print(const char *text)
{
    while (*text != '\0')
    {
        Ex_PutChar((uint8_t)*text);
        text++;
    }
}

void Ex_PrintU32(uint32_t value)
{
    char digits[10];
    uint32_t n = 0U;

    do
    {
        digits[n] = (char)('0' + (char)(value % 10U));
        value /= 10U;
        n++;
    } while (value != 0U);
    while (n > 0U)
    {
        n--;
        Ex_PutChar((uint8_t)digits[n]);
    }
}

void Ex_PrintI32(int32_t value)
{
    if (value < 0)
    {
        Ex_PutChar((uint8_t)'-');
        /* Two's complement magnitude, INT32_MIN included. */
        Ex_PrintU32((uint32_t)0U - (uint32_t)value);
    }
    else
    {
        Ex_PrintU32((uint32_t)value);
    }
}

void Ex_PrintHex(uint32_t value)
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t shift = 32U;

    Ex_Print("0x");
    while (shift > 0U)
    {
        shift -= 4U;
        Ex_PutChar((uint8_t)hex[(value >> shift) & 0xFU]);
    }
}

uint8_t Ex_GetChar(uint8_t *byte)
{
    uint32_t errors = 0U;
    SPL_Status status = USART_TryRead(EX_CONSOLE, byte);

    if (status == SPL_OK)
    {
        return 1U;
    }
    if (status == SPL_ERR_HW)
    {
        /* Overrun / framing / noise. Report it, then clear the flags (driver rule: capture
         * before clearing). The frame stays in RDR: the next call returns it, possibly
         * corrupt. */
        EX_CHECK(USART_ErrorFlags(EX_CONSOLE, &errors));
        EX_CHECK(USART_ClearErrorFlags(EX_CONSOLE, errors));
        Ex_Print("\r\n[console rx error ");
        Ex_PrintHex(errors);
        Ex_Print("]\r\n");
        return 0U;
    }
    if (status != SPL_WOULD_BLOCK)
    {
        Ex_Fatal(status, (uint32_t)__LINE__);
    }
    return 0U;
}

uint8_t Ex_ConsoleIdle(void)
{
    uint8_t complete = 0U;

    EX_CHECK(USART_TxComplete(EX_CONSOLE, &complete));
    return complete;
}
