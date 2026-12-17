/* SPDX-License-Identifier: MIT */
/* QSPI_FlashJedecId: reads a serial NOR flash (W25Qxx / MX25Lxx / IS25LPxx, 3.3 V) on QUADSPI in
 * single-line mode, read only: release from deep power-down (0xAB), JEDEC ID (0x9F, 3 bytes),
 * status register 1 (0x05), 16 bytes at address 0 with Fast Read (0x0B, 24-bit address, 8 dummy
 * cycles), then the same 16 bytes through the memory-mapped window at 0x9000 0000, and finally
 * the way back from memory-mapped to indirect mode (errata workaround) with one more status read.
 * Nothing is ever written or erased.
 * Wiring (QUADSPI1 bank 1, all AF10, RM0440 / DS12288 AF table; NUCLEO-G474RE morpho pins):
 *   PB10 CLK, PB11 BK1_NCS, PB1 IO0 (flash DI), PB0 IO1 (flash DO), PA7 IO2 (/WP), PA6 IO3
 *   (/HOLD or /RESET). In every single-line phase the QUADSPI drives IO2 = 0 (/WP active: only
 *   status-register writes are blocked, harmless here) and IO3 = 1 (/HOLD inactive), RM0440
 *   20.3.4; the internal pull-ups only define the lines between commands. No external resistor
 *   is needed for this read-only test.
 * Clock: kernel clock HSI16 = 16 MHz, prescaler 1: CLK = 16 MHz / (1 + 1) = 8 MHz (every 25Q part
 * accepts 0x0B and 0x03 far above that). One 16-byte Fast Read = 8 + 24 + 8 + 128 = 168 clocks
 * = 21 us; every wait below is bounded by 5 ms.
 * FSIZE: flash_size 23 = 2^24 bytes = 16 MB (128 Mbit). For a smaller part this is larger than
 * the memory: harmless here (only offsets 0..15 are read); for production set it from the JEDEC
 * capacity byte. ES0430 2.6.4 (last byte of the FSIZE region in memory-mapped mode) does not
 * apply to offsets 0..15.
 * Shows: QSPI_Init with interrupts masked (ES0430 2.6.3: the workaround inside QSPI_Init has a
 * 127-kernel-clock window) and the SR flags cleared after QSPI_Enable (contract O-6);
 * QSPI_GetStartTrigger deciding whether the CCR write (QSPI_CommConfig) or the AR write
 * (QSPI_SetAddress) starts a command; an instruction-only command as indirect write with no data
 * phase (an indirect read with no phase would hang, ES0430 2.6.1); TCF cleared before the next
 * trigger (the driver refuses a trigger with TCF = 1); the memory-mapped exit sequence
 * QSPI_Abort, bounded QSPI_AbortPoll, TCF clear, QSPI_Disable, QSPI_Init (ES0430 2.6.3: a command
 * after memory-mapped mode needs the workaround again; QSPI_CommConfig returns STATE otherwise).
 * QUADSPI exists on G471/473/474/483/484/491/4A1, not on G431/441/411/414. */
#include "ex_board.h"

#if defined(QUADSPI)

#define QSPI_PRESCALER 1U /* 16 MHz / 2 = 8 MHz */
#define QSPI_FSIZE 23U    /* 2^(23 + 1) = 16 MB */
#define CMD_TIMEOUT_MS 5U /* one command here takes at most 21 us */
#define READ_LEN 16U
#define CMD_RELEASE_PD 0xABU
#define CMD_JEDEC_ID 0x9FU
#define CMD_READ_SR1 0x05U
#define CMD_FAST_READ 0x0BU

static void Pin(GPIO_TypeDef *port, uint32_t pin_number, uint32_t pull)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(port));
    GPIO_StructInit(&pin);
    pin.pins = 1UL << pin_number;
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_PUSH_PULL;
    pin.speed = (uint32_t)GPIO_SPEED_HIGH;
    pin.pull = pull;
    pin.alternate = 10U; /* AF10 = QUADSPI1 on all six pins */
    EX_CHECK(GPIO_Init(port, &pin));
}

static void QspiPins(void)
{
    Pin(GPIOB, 10U, (uint32_t)GPIO_NO_PULL); /* CLK */
    Pin(GPIOB, 11U, (uint32_t)GPIO_PULL_UP); /* BK1_NCS: flash deselected while the pin floats */
    Pin(GPIOB, 1U, (uint32_t)GPIO_NO_PULL);  /* IO0 */
    Pin(GPIOB, 0U, (uint32_t)GPIO_NO_PULL);  /* IO1 */
    Pin(GPIOA, 7U, (uint32_t)GPIO_PULL_UP);  /* IO2 = /WP: driven 0 during commands */
    Pin(GPIOA, 6U, (uint32_t)GPIO_PULL_UP);  /* IO3 = /HOLD: driven 1 during commands */
}

/* QSPI_Init (with the ES0430 2.6.3 workaround) inside a short PRIMASK section, retried while it
 * reports BUSY (bounded), then enable and clear the flags the workaround may have set. */
static void QspiStart(void)
{
    QSPI_InitTypeDef init = {0};
    uint32_t t0 = Ex_Millis();
    SPL_Status status;

    init.prescaler = (uint8_t)QSPI_PRESCALER;
    init.fifo_threshold = 0U;
    init.sample_shift = 1U; /* sample half a clock later: margin for the flash output delay */
    init.dual_flash = 0U;
    init.flash_select = 0U;
    init.flash_size = (uint8_t)QSPI_FSIZE;
    init.cs_high_time = 1U; /* NCS high >= 2 CLK = 250 ns between commands (tSHSL 50..100 ns) */
    init.clock_mode = 0U;   /* SPI mode 0 */
    do
    {
        uint32_t primask = __get_PRIMASK();

        __disable_irq();
        status = QSPI_Init(&init);
        __set_PRIMASK(primask);
        if ((status == SPL_BUSY) && (Ex_Expired(t0, CMD_TIMEOUT_MS) != 0U))
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    } while (status == SPL_BUSY);
    EX_CHECK(status);
    EX_CHECK(QSPI_Enable());
    EX_CHECK(QSPI_ClearFlags(QSPI_FLAGS_CLEARABLE)); /* contract O-6 */
}

/* Waits for TCF (bounded), reports TEF, then clears TCF so the next command may start. */
static void WaitComplete(void)
{
    uint32_t sr = 0U;
    uint32_t t0 = Ex_Millis();

    EX_CHECK(QSPI_GetStatus(&sr));
    while ((sr & (QSPI_FLAG_TC | QSPI_FLAG_TE)) == 0U)
    {
        if (Ex_Expired(t0, CMD_TIMEOUT_MS) != 0U)
        {
            Ex_Print("QSPI command did not complete, SR ");
            Ex_PrintHex(sr);
            Ex_Print("\r\n");
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        EX_CHECK(QSPI_GetStatus(&sr));
    }
    if ((sr & QSPI_FLAG_TE) != 0U)
    {
        Ex_Print("QSPI transfer error (TEF), SR ");
        Ex_PrintHex(sr);
        Ex_Print("\r\n");
        Ex_Fatal(SPL_ERR_HW, (uint32_t)__LINE__);
    }
    EX_CHECK(QSPI_ClearFlags(QSPI_FLAG_TC));
}

/* Starts cmd with whichever register write QSPI_GetStartTrigger names. */
static void Issue(const QSPI_CommTypeDef *cmd, uint32_t address)
{
    uint32_t trigger = 0U;

    EX_CHECK(QSPI_GetStartTrigger(cmd, &trigger));
    EX_CHECK(QSPI_CommConfig(cmd)); /* starts the command when trigger == CCR */
    if (trigger == QSPI_TRIGGER_AR)
    {
        EX_CHECK(QSPI_SetAddress(address));
    }
}

/* Instruction only (e.g. 0xAB): an indirect write without data phase, CCR is the trigger. */
static void Command(uint8_t instruction)
{
    QSPI_CommTypeDef cmd = {0};

    cmd.fmode = QSPI_FMODE_INDIRECT_WRITE;
    cmd.instruction = instruction;
    cmd.imode = QSPI_LINES_1;
    cmd.admode = QSPI_LINES_NONE;
    cmd.abmode = QSPI_LINES_NONE;
    cmd.dmode = QSPI_LINES_NONE;
    Issue(&cmd, 0U);
    WaitComplete();
}

/* Indirect read of len bytes; with_address: 24-bit address phase plus dcyc dummy clocks. */
static void Read(uint8_t instruction, uint8_t with_address, uint32_t address, uint8_t dcyc,
                 uint8_t *data, uint32_t len)
{
    QSPI_CommTypeDef cmd = {0};
    uint32_t i;

    cmd.dlr = len - 1U;
    cmd.fmode = QSPI_FMODE_INDIRECT_READ;
    cmd.instruction = instruction;
    cmd.imode = QSPI_LINES_1;
    cmd.admode = (with_address != 0U) ? QSPI_LINES_1 : QSPI_LINES_NONE;
    cmd.adsize = QSPI_SIZE_24;
    cmd.abmode = QSPI_LINES_NONE;
    cmd.dcyc = dcyc;
    cmd.dmode = QSPI_LINES_1;
    Issue(&cmd, address);
    for (i = 0U; i < len; i++)
    {
        EX_WAIT(QSPI_TryRead8(&data[i]), CMD_TIMEOUT_MS);
    }
    WaitComplete();
}

/* Memory-mapped Fast Read: the first AHB access starts the command; NCS stays low after it (no
 * timeout counter, QSPI_Init default) until QSPI_Abort. */
static void ReadMapped(uint8_t *data, uint32_t len)
{
    QSPI_CommTypeDef cmd = {0};
    const volatile uint8_t *window = (const volatile uint8_t *)QSPI_BASE;
    uint32_t t0;
    uint32_t i;

    cmd.dlr = 0U; /* not used in memory-mapped mode */
    cmd.fmode = QSPI_FMODE_MEMORY_MAPPED;
    cmd.instruction = CMD_FAST_READ;
    cmd.imode = QSPI_LINES_1;
    cmd.admode = QSPI_LINES_1;
    cmd.adsize = QSPI_SIZE_24;
    cmd.abmode = QSPI_LINES_NONE;
    cmd.dcyc = 8U;
    cmd.dmode = QSPI_LINES_1;
    EX_CHECK(QSPI_CommConfig(&cmd));
    for (i = 0U; i < len; i++)
    {
        data[i] = window[i]; /* bus waits for the flash: 21 us for the first byte at most */
    }

    /* Way back to indirect mode: abort (NCS high, TCF set by the abort), then Disable + Init
     * for ES0430 2.6.3. */
    EX_CHECK(QSPI_Abort());
    t0 = Ex_Millis();
    for (;;)
    {
        SPL_Status status = QSPI_AbortPoll();

        if (status == SPL_OK)
        {
            break;
        }
        if (status != SPL_WOULD_BLOCK)
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
        if (Ex_Expired(t0, CMD_TIMEOUT_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    }
    EX_CHECK(QSPI_ClearFlags(QSPI_FLAG_TC));
    EX_CHECK(QSPI_Disable());
    QspiStart();
}

static void PrintBytes(const char *label, const uint8_t *data, uint32_t len)
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t i;

    Ex_Print(label);
    for (i = 0U; i < len; i++)
    {
        char text[4];

        text[0] = ' ';
        text[1] = hex[data[i] >> 4U];
        text[2] = hex[data[i] & 0x0FU];
        text[3] = '\0';
        Ex_Print(text);
    }
    Ex_Print("\r\n");
}

int main(void)
{
    uint8_t id[3] = {0U, 0U, 0U};
    uint8_t sr1 = 0U;
    uint8_t indirect[READ_LEN];
    uint8_t mapped[READ_LEN];
    uint32_t bad = 0U;
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nQSPI_FlashJedecId: serial NOR on QUADSPI bank 1 (PB10 CLK, PB11 NCS, PB1/PB0/"
             "PA7/PA6 IO0..3), read only\r\n");
    /* Kernel clock while QUADSPI is still off (RCC caller duty), then the AHB3 clock. */
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_QSPI, RCC_KCLK_HSI16));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_QSPI));
    QspiPins();
    QspiStart();

    Command(CMD_RELEASE_PD);
    Ex_DelayMs(1U); /* tRES1 <= 30 us after 0xAB */
    Read(CMD_JEDEC_ID, 0U, 0U, 0U, id, 3U);
    Read(CMD_READ_SR1, 0U, 0U, 0U, &sr1, 1U);
    Ex_Print("JEDEC ID: manufacturer ");
    Ex_PrintHex(id[0]);
    Ex_Print(", type ");
    Ex_PrintHex(id[1]);
    Ex_Print(", capacity ");
    Ex_PrintHex(id[2]);
    Ex_Print(" (2^n bytes)\r\nstatus register 1: ");
    Ex_PrintHex(sr1);
    Ex_Print("\r\n");
    if (((id[0] == 0x00U) && (id[1] == 0x00U)) || ((id[0] == 0xFFU) && (id[1] == 0xFFU)))
    {
        Ex_Print("no flash answers (all 0x00 / 0xFF): check wiring and 3.3 V\r\n");
        bad = 1U;
    }

    Read(CMD_FAST_READ, 1U, 0x000000UL, 8U, indirect, READ_LEN);
    ReadMapped(mapped, READ_LEN);
    Read(CMD_READ_SR1, 0U, 0U, 0U, &sr1, 1U); /* indirect mode works again after the exit */
    PrintBytes("indirect 0x0B @0: ", indirect, READ_LEN);
    PrintBytes("mapped   0x9000 0000:", mapped, READ_LEN);
    for (i = 0U; i < READ_LEN; i++)
    {
        if (mapped[i] != indirect[i])
        {
            bad = 1U;
        }
    }
    Ex_Print("status after memory-mapped exit: ");
    Ex_PrintHex(sr1);
    Ex_Print("\r\n");
    Ex_Print((bad == 0U) ? "QSPI flash read OK\r\n" : "QSPI flash read FAILED\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = OK, fast blink = failed */
        Ex_DelayMs((bad == 0U) ? 1000U : 100U);
    }
}

#else /* QUADSPI */

int main(void)
{
    Ex_Init();
    Ex_Print("\r\nQSPI_FlashJedecId: needs a SKU with QUADSPI (NUCLEO-G474RE)\r\n");
    for (;;)
    {
    }
}

#endif /* QUADSPI */
