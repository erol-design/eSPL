/* SPDX-License-Identifier: MIT */
/* I2C_Eeprom24C: page write to a 24Cxx serial EEPROM at address 0x50 and read-back. The example
 * reads one page, adds 0x11 to every byte, writes the page, polls the EEPROM until its internal
 * write cycle ends (ACK polling, bounded by 10 ms; tWR is at most 5 ms), reads the page again and
 * compares. Each reset therefore writes new values (one page write per run: no wear concern).
 * Default part: 24C02 (1 address byte, 8-byte page). For 24C32..24C512 set EE_ADDR_BYTES 2 and
 * EE_PAGE to the datasheet page size (32, 64 or 128).
 * Wiring on NUCLEO-G431RB: I2C2 SCL PA9 (Arduino D8), SDA PA8 (Arduino D7), both AF4; EEPROM
 * A0..A2 to GND (address 0x50), WP to GND, VCC 3.3 V. Most EEPROM modules carry the pull-ups; the
 * internal pull-ups are only a fallback.
 * Why not the Arduino I2C pins D15 / D14 (PB8 / PB9, I2C1)? PB8 is also BOOT0: with the default
 * option bytes (nSWBOOT0 = 1) a module pull-up on SCL holds BOOT0 high at reset and the MCU
 * starts the system bootloader instead of this program.
 * Clock: I2C2 kernel clock HSI16 = 16 MHz, TIMINGR 0x30420F13 for 100 kHz (RM0440 Table 360).
 * Errata: ES0431 2.11.1 (I2CCLK >= 4 MHz in Sm) and 2.11.5 (PCLK1 / I2CCLK = 1, not in 1.5..3)
 * are met by this clock choice.
 * Shows: a random read as write-address (I2C_StartNoStop, software end) + repeated START
 * (I2C_Restart with AUTOEND), a page write that stays inside one page (the EEPROM wraps inside the
 * page otherwise; CCL-2 I2C-29), ACK polling as the end-of-write-cycle test with a time bound
 * (CCL-2 I2C-28: a NACK during the cycle is normal, so it is cleared and counted there, and an
 * error everywhere else), STOPF acknowledged by the application after every AUTOEND transfer. */
#include "ex_board.h"

#define EE_I2C I2C2
#define I2C_TIMINGR_100K_16MHZ 0x30420F13UL
#define EE_ADDRESS 0x50U
#define EE_ADDR_BYTES 1U     /* 24C01 / 02 / 04 / 08 / 16: 1; 24C32 and larger: 2 */
#define EE_PAGE 8U           /* 24C02: 8; 24C04..16: 16; 24C32 / 64: 32; 24C128 / 256: 64; */
                             /* 24C512: 128 */
#define EE_MEM_ADDRESS 0x80U /* page aligned for every page size above (0x40 is not for 128) */
#define EE_WRITE_CYCLE_MS 10U
#define BYTE_TIMEOUT_MS 5U /* one byte at 100 kHz = 90 us */

static void I2cPins(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOA));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 8U) | (1UL << 9U); /* PA8 SDA, PA9 SCL */
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_OPEN_DRAIN; /* I2C is open drain */
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_PULL_UP;
    pin.alternate = 4U; /* AF4 = I2C2 on PA8 / PA9 */
    EX_CHECK(GPIO_Init(GPIOA, &pin));
}

/* A NACK outside the ACK poll: the EEPROM is missing or busy. Report it and stop. */
static void Nack(const char *where, uint32_t line)
{
    uint32_t errors = 0U;

    EX_CHECK(I2C_GetErrors(EE_I2C, &errors));
    Ex_Print(where);
    Ex_Print(": no ACK, flags ");
    Ex_PrintHex(errors);
    Ex_Print(" (check wiring, A0..A2, VCC)\r\n");
    Ex_Fatal(SPL_ERR_HW, line);
}

static void PutByte(uint8_t byte, const char *where)
{
    uint32_t t0 = Ex_Millis();
    SPL_Status status = I2C_TryWrite(EE_I2C, byte);

    while (status == SPL_WOULD_BLOCK)
    {
        if (Ex_Expired(t0, BYTE_TIMEOUT_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        status = I2C_TryWrite(EE_I2C, byte);
    }
    if (status == SPL_ERR_HW)
    {
        Nack(where, (uint32_t)__LINE__);
    }
    EX_CHECK(status);
}

static uint8_t GetByte(void)
{
    uint8_t byte = 0U;
    uint32_t t0 = Ex_Millis();
    SPL_Status status = I2C_TryRead(EE_I2C, &byte);

    while (status == SPL_WOULD_BLOCK)
    {
        if (Ex_Expired(t0, BYTE_TIMEOUT_MS) != 0U)
        {
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
        status = I2C_TryRead(EE_I2C, &byte);
    }
    if (status == SPL_ERR_HW)
    {
        Nack("read", (uint32_t)__LINE__);
    }
    EX_CHECK(status);
    return byte;
}

static void WaitStop(void)
{
    uint8_t stop = 0U;

    EX_WAIT_FLAG(I2C_StopDetected(EE_I2C, &stop), stop, BYTE_TIMEOUT_MS);
    EX_CHECK(I2C_ClearStop(EE_I2C));
}

static void PutMemAddress(uint32_t mem, const char *where)
{
#if EE_ADDR_BYTES == 2U
    PutByte((uint8_t)(mem >> 8U), where);
#endif
    PutByte((uint8_t)(mem & 0xFFU), where);
}

/* Random read: address phase without STOP, repeated START, read with AUTOEND. */
static void ReadPage(uint8_t *data)
{
    uint8_t complete = 0U;
    uint32_t i;

    EX_WAIT(I2C_StartNoStop(EE_I2C, EE_ADDRESS, (uint8_t)EE_ADDR_BYTES, 0U), BYTE_TIMEOUT_MS);
    PutMemAddress(EE_MEM_ADDRESS, "read address");
    EX_WAIT_FLAG(I2C_TransferComplete(EE_I2C, &complete), complete, BYTE_TIMEOUT_MS);
    EX_WAIT(I2C_Restart(EE_I2C, EE_ADDRESS, (uint8_t)EE_PAGE, 1U, 1U), BYTE_TIMEOUT_MS);
    for (i = 0U; i < EE_PAGE; i++)
    {
        data[i] = GetByte();
    }
    WaitStop();
}

/* Page write: address bytes and data in one transfer, AUTOEND; the write cycle starts at STOP. */
static void WritePage(const uint8_t *data)
{
    uint32_t i;

    EX_WAIT(I2C_Start(EE_I2C, EE_ADDRESS, (uint8_t)(EE_ADDR_BYTES + EE_PAGE), 0U), BYTE_TIMEOUT_MS);
    PutMemAddress(EE_MEM_ADDRESS, "write address");
    for (i = 0U; i < EE_PAGE; i++)
    {
        PutByte(data[i], "write data");
    }
    WaitStop();
}

/* ACK polling: during the write cycle the EEPROM does not acknowledge its address. Each probe is
 * a one-byte read (harmless). Returns the number of NACKed probes; stops after the time bound. */
static uint32_t WaitWriteCycle(void)
{
    uint32_t t0 = Ex_Millis();
    uint32_t nacks = 0U;

    for (;;)
    {
        uint8_t byte = 0U;
        uint32_t t1;
        SPL_Status status;

        EX_WAIT(I2C_Start(EE_I2C, EE_ADDRESS, 1U, 1U), BYTE_TIMEOUT_MS);
        t1 = Ex_Millis();
        status = I2C_TryRead(EE_I2C, &byte);
        while (status == SPL_WOULD_BLOCK)
        {
            if (Ex_Expired(t1, BYTE_TIMEOUT_MS) != 0U)
            {
                Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
            }
            status = I2C_TryRead(EE_I2C, &byte);
        }
        if (status == SPL_OK)
        {
            WaitStop();
            return nacks; /* acknowledged: the write cycle is over */
        }
        if (status != SPL_ERR_HW)
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
        else
        {
            uint32_t errors = 0U;

            EX_CHECK(I2C_GetErrors(EE_I2C, &errors));
            if (errors != I2C_ISR_NACKF)
            {
                Nack("ack poll", (uint32_t)__LINE__); /* bus error / arbitration: not busy */
            }
            EX_CHECK(I2C_ClearErrorFlags(EE_I2C, errors)); /* NACK = still writing */
            WaitStop(); /* the controller sends STOP after an address NACK by itself */
            nacks++;
        }
        if (Ex_Expired(t0, EE_WRITE_CYCLE_MS) != 0U)
        {
            Ex_Print("write cycle longer than 10 ms\r\n");
            Ex_Fatal(SPL_ERR_TIMEOUT, (uint32_t)__LINE__);
        }
    }
}

static void PrintPage(const char *label, const uint8_t *data)
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t i;

    Ex_Print(label);
    for (i = 0U; i < EE_PAGE; i++)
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
    uint8_t before[EE_PAGE];
    uint8_t written[EE_PAGE];
    uint8_t after[EE_PAGE];
    uint32_t errors = 0U;
    uint32_t polls;
    uint32_t t0;
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nI2C_Eeprom24C: 24Cxx at 0x50 on I2C2 (PA9 SCL D8, PA8 SDA D7), page write + "
             "read\r\n");
    I2cPins();
    /* Kernel clock while I2C2 is still off (RCC caller duty), then the bus clock. */
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_I2C2, RCC_KCLK_HSI16));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_I2C2));
    EX_CHECK(I2C_MasterInit(EE_I2C, I2C_TIMINGR_100K_16MHZ));

    ReadPage(before);
    for (i = 0U; i < EE_PAGE; i++)
    {
        written[i] = (uint8_t)(before[i] + 0x11U);
    }
    WritePage(written);
    t0 = Ex_Millis();
    polls = WaitWriteCycle();
    Ex_Print("write cycle: ");
    Ex_PrintU32(polls);
    Ex_Print(" NACKed polls, about ");
    Ex_PrintU32(Ex_Millis() - t0);
    Ex_Print(" ms\r\n");
    ReadPage(after);

    PrintPage("before: ", before);
    PrintPage("written:", written);
    PrintPage("read:   ", after);
    for (i = 0U; i < EE_PAGE; i++)
    {
        if (after[i] != written[i])
        {
            errors++;
        }
    }
    Ex_Print((errors == 0U) ? "EEPROM page write OK\r\n" : "EEPROM page write FAILED\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = OK, fast blink = failed */
        Ex_DelayMs((errors == 0U) ? 1000U : 100U);
    }
}
