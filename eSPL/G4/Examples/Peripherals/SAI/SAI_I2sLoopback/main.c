/* SPDX-License-Identifier: MIT */
/* SAI_I2sLoopback: SAI1 block A is an I2S master transmitter, block B an I2S slave receiver
 * synchronous with A (SYNCEN = internal: B uses A's bit clock and frame sync inside SAI1, only
 * the data line leaves the chip). 32 stereo frames of 16-bit samples go out on SD_A and come back
 * on SD_B through one jumper; every sample must arrive in its own channel.
 * Wiring on NUCLEO-G431RB (pins of the bench test T41, Examples/G431_HwTest/hwtest_sai.c):
 *   PC1  (Arduino A4)  SAI1_SD_A  AF13  to  PB5 (Arduino D4) SAI1_SD_B AF12   (the jumper)
 *   PB10 (Arduino D6)  SAI1_SCK_A AF14  bit clock, not wired (scope probe optional)
 *   PA9  (Arduino D8)  SAI1_FS_A  AF14  word select, not wired
 * Bench finding O-6 (2026-11-18, not in RM0440 Rev 9): the master bit clock runs only with SCK_A
 * in its alternate function, and the internally synchronous block B receives nothing unless FS_A
 * is in its alternate function too. Both are mapped here even though nothing is connected.
 * I2S (Philips) built from the free protocol, RM0440 43.4.11:
 *   2 slots x 16 bit = 32-bit frame (FRL 31), FS active low for half a frame (FSALL 15, FSPOL 0:
 *   low = left channel), FS = channel identification (FSDEF 1), FS one bit before the MSB
 *   (FSOFF 1), MSB first, data changes on the SCK falling edge and is sampled on the rising
 *   edge (CKSTR 1 on both blocks).
 * Clock: kernel clock HSI16 = 16 MHz, NODIV 0, MCKDIV 2, OSR 0: MCLK = 16 MHz / 2 = 8 MHz,
 * FS = MCLK / 256 = 31.25 kHz, SCK = 32 x FS = 1 MHz (printed from SAI_CalcClocks). An audio rate
 * like 48 kHz needs a PLL kernel clock (PLLQ / PLLP); the loop-back does not care.
 * Shows: SAI_BlockInit with SAIEN = 0 for both blocks; the master FIFO preloaded before the
 * enable (FIFO depth 8); the enable order of RM0440 43.4.4 (synchronous slave B before the clock
 * master A); SAI_TryWrite / SAI_TryRead with WOULD_BLOCK as "FIFO full / empty" and a time bound
 * (a slave without SCK never progresses); SAI_GetFlags for an overrun on B; and the disable order
 * of RM0440 43.4.15 (master first, slave right after, both polled with SAI_IsDisabled). */
#include "ex_board.h"

#if defined(SAI1)

#define SAI_A SAI1_Block_A
#define SAI_B SAI1_Block_B
#define KER_HZ 16000000UL /* HSI16 */
#define FRAMES 32U
#define WORDS (2U * FRAMES)   /* left, right, left, right, ... */
#define TAIL 8U               /* zero words after the data: they push the last frames through */
#define PRELOAD 8U            /* FIFO depth of a block */
#define MAX_OFFSET 2U         /* start offset tolerated in words (bench test T41) */
#define STREAM_TIMEOUT_MS 50U /* 72 words at 62500 words/s = 1.2 ms */

static uint32_t g_tx[WORDS + TAIL];
static uint32_t g_rx[WORDS + TAIL];

static void Pin(GPIO_TypeDef *port, uint32_t pin_number, uint32_t af, uint32_t pull)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(port));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << pin_number;
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_HIGH;
    pin.pull = pull;
    pin.alternate = af;
    EX_CHECK(GPIO_Init(port, &pin));
}

static void SaiPins(void)
{
    Pin(GPIOC, 1U, 13U, (uint32_t)GPIO_NO_PULL);   /* SD_A */
    Pin(GPIOB, 5U, 12U, (uint32_t)GPIO_PULL_DOWN); /* SD_B: reads 0 without the jumper */
    Pin(GPIOB, 10U, 14U, (uint32_t)GPIO_NO_PULL);  /* SCK_A: required for the bit clock (O-6) */
    Pin(GPIOA, 9U, 14U, (uint32_t)GPIO_NO_PULL);   /* FS_A: required for the sync slave (O-6) */
}

/* Common I2S frame for both blocks (a synchronous slave must use the master's frame format). */
static void I2sConfig(SAI_BlockInitTypeDef *c, uint32_t mode, uint32_t sync)
{
    c->mode = mode;
    c->protocol = SAI_PROTOCOL_FREE;
    c->data_size = SAI_DS_16;
    c->lsb_first = 0U;
    c->clock_strobe = 1U; /* change on SCK falling, sample on rising (I2S) */
    c->sync = sync;
    c->mono = 0U;
    c->out_drive = (mode == SAI_MODE_MASTER_TX) ? 1U : 0U;
    c->no_div = 0U;
    c->mck_div = (mode == SAI_MODE_MASTER_TX) ? 2U : 0U; /* slave: no clock generation */
    c->osr = 0U;
    c->mck_en = 0U; /* no MCLK pin needed */
    c->fifo_threshold = SAI_FTH_EMPTY;
    c->tris = 0U;
    c->mute = 0U;
    c->mute_value = 0U;
    c->mute_count = 0U;
    c->complement = 0U;
    c->companding = SAI_COMP_NONE;
    c->frl = 31U;          /* 32 bit clocks per frame */
    c->fsall = 15U;        /* FS low for 16 bit clocks (left), high for 16 (right) */
    c->fs_definition = 1U; /* FS identifies the channel */
    c->fs_polarity = 0U;   /* active low: left channel while FS is low */
    c->fs_offset = 1U;     /* FS changes one bit before the MSB (Philips I2S) */
    c->first_bit_offset = 0U;
    c->slot_size = SAI_SLOTSZ_DATASIZE;
    c->nbslot = 1U;        /* 2 slots */
    c->slot_enable = 0x3U; /* slots 0 (left) and 1 (right) */
}

static void Stop(void)
{
    uint8_t disabled_a = 0U;
    uint8_t disabled_b = 0U;
    uint32_t t0;

    /* RM0440 43.4.15: the clock-providing block first, the synchronous slave right after (in the
     * same frame); both finish the current frame (32 us) before SAIEN reads 0. */
    EX_CHECK(SAI_Disable(SAI_A));
    EX_CHECK(SAI_Disable(SAI_B));
    t0 = Ex_Millis();
    while ((disabled_a == 0U) || (disabled_b == 0U))
    {
        EX_CHECK(SAI_IsDisabled(SAI_A, &disabled_a));
        EX_CHECK(SAI_IsDisabled(SAI_B, &disabled_b));
        if (Ex_Expired(t0, 5U) != 0U)
        {
            Ex_Print("SAI disable did not complete (frame never ended)\r\n");
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    }
}

int main(void)
{
    SAI_BlockInitTypeDef cfg_a = {0};
    SAI_BlockInitTypeDef cfg_b = {0};
    SAI_ClocksTypeDef clocks;
    uint32_t written = PRELOAD;
    uint32_t received = 0U;
    uint32_t flags_b = 0U;
    uint32_t offset = 0xFFU;
    uint32_t bad = 0U;
    uint32_t t0;
    uint32_t i;
    uint32_t k;

    Ex_Init();
    Ex_Print("\r\nSAI_I2sLoopback: SAI1 A I2S master TX -> B sync slave RX, wire PC1 (A4) to PB5 "
             "(D4)\r\n");
    for (i = 0U; i < FRAMES; i++)
    {
        uint16_t left = (uint16_t)(i * 0x0811U);
        g_tx[2U * i] = left;                     /* slot 0: left */
        g_tx[(2U * i) + 1U] = (uint16_t)(~left); /* slot 1: right */
    }
    for (i = WORDS; i < (WORDS + TAIL); i++)
    {
        g_tx[i] = 0U;
    }

    /* Clean start: RCC reset of SAI1, kernel clock while SAI1 is off, then the bus clock. */
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_SAI1, RCC_KCLK_HSI16));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_SAI1));
    EX_CHECK(RCC_AssertPeriphReset(RCC_PERIPH_SAI1));
    EX_CHECK(RCC_ReleasePeriphReset(RCC_PERIPH_SAI1));
    SaiPins();

    I2sConfig(&cfg_a, SAI_MODE_MASTER_TX, SAI_SYNC_ASYNC);
    I2sConfig(&cfg_b, SAI_MODE_SLAVE_RX, SAI_SYNC_INTERNAL);
    EX_CHECK(SAI_CalcClocks(KER_HZ, &cfg_a, &clocks));
    Ex_Print("MCLK ");
    Ex_PrintU32(clocks.mclk_hz);
    Ex_Print(" Hz, SCK ");
    Ex_PrintU32(clocks.sck_hz);
    Ex_Print(" Hz, FS ");
    Ex_PrintU32(clocks.fs_hz);
    Ex_Print(" Hz\r\n");

    EX_CHECK(SAI_BlockInit(SAI_A, &cfg_a));
    EX_CHECK(SAI_BlockInit(SAI_B, &cfg_b));
    for (i = 0U; i < PRELOAD; i++)
    {
        EX_CHECK(SAI_TryWrite(SAI_A, g_tx[i])); /* SAIEN = 0: FIFO preload */
    }
    EX_CHECK(SAI_Enable(SAI_B)); /* synchronous slave first (RM0440 43.4.4) */
    EX_CHECK(SAI_Enable(SAI_A)); /* the clocks start here */

    /* Stream the rest into A and collect everything from B, bounded in time. */
    t0 = Ex_Millis();
    while (received < (WORDS + TAIL))
    {
        uint32_t word = 0U;
        SPL_Status status;

        if (written < (WORDS + TAIL))
        {
            status = SAI_TryWrite(SAI_A, g_tx[written]);
            if (status == SPL_OK)
            {
                written++;
            }
            else if (status != SPL_WOULD_BLOCK)
            {
                Ex_Fatal(status, (uint32_t)__LINE__);
            }
            else
            {
                /* FIFO full */
            }
        }
        status = SAI_TryRead(SAI_B, &word);
        if (status == SPL_OK)
        {
            g_rx[received] = word & 0xFFFFU; /* 16-bit data in the low half of the word */
            received++;
        }
        else if (status != SPL_WOULD_BLOCK)
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
        else
        {
            /* nothing received yet */
        }
        if (Ex_Expired(t0, STREAM_TIMEOUT_MS) != 0U)
        {
            break; /* reported below: received < expected */
        }
    }
    EX_CHECK(SAI_GetFlags(SAI_B, &flags_b));
    Stop();

    /* The receiver may start a frame late; find the offset at which the data lines up. An odd
     * offset would put left samples into the right channel. */
    if (received == (WORDS + TAIL))
    {
        for (k = 0U; (k <= MAX_OFFSET) && (offset == 0xFFU); k++)
        {
            bad = 0U;
            for (i = 0U; i < WORDS; i++)
            {
                if (g_rx[i + k] != g_tx[i])
                {
                    bad++;
                }
            }
            if (bad == 0U)
            {
                offset = k;
            }
        }
    }

    Ex_Print("received ");
    Ex_PrintU32(received);
    Ex_Print(" of ");
    Ex_PrintU32(WORDS + TAIL);
    Ex_Print(" words, B flags ");
    Ex_PrintHex(flags_b);
    Ex_Print("\r\n");
    if (offset != 0xFFU)
    {
        Ex_Print("data lined up at word offset ");
        Ex_PrintU32(offset);
        Ex_Print(", frame 1: left ");
        Ex_PrintHex(g_rx[offset + 2U]);
        Ex_Print(" right ");
        Ex_PrintHex(g_rx[offset + 3U]);
        Ex_Print("\r\n");
    }
    else
    {
        Ex_Print("first words received: ");
        Ex_PrintHex(g_rx[0]);
        Ex_Print(" ");
        Ex_PrintHex(g_rx[1]);
        Ex_Print("\r\n");
    }
    bad = ((offset == 0xFFU) || ((offset & 1U) != 0U) || ((flags_b & SAI_FLAG_OVRUDR) != 0U)) ? 1U
                                                                                              : 0U;
    Ex_Print((bad == 0U) ? "I2S loop-back OK, 32 stereo frames\r\n"
                         : "I2S loop-back FAILED (check the jumper)\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = OK, fast blink = failed */
        Ex_DelayMs((bad == 0U) ? 1000U : 100U);
    }
}

#else /* SAI1 */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nSAI_I2sLoopback: needs a SKU with SAI1 (NUCLEO-G431RB)\r\n");
    for (;;)
    {
    }
}

#endif /* SAI1 */
