/* SPDX-License-Identifier: MIT */
/* I2C_MasterSlave: I2C1 as controller (master) talks to I2C2 as target (slave, own address 0x3A)
 * on the same board, 100 kHz. The controller writes 4 bytes to the target, then reads 4 bytes
 * back; the target answers each received byte + 1. Both sides run in one main loop: every driver
 * call returns at once (WOULD_BLOCK = not yet), and the I2C hardware stretches SCL while one side
 * waits for the other, so the two state machines can be served alternately without interrupts.
 * Wiring on NUCLEO-G0B1RE (two jumpers):
 *   PB8 (Arduino D15, I2C1_SCL) to PB10 (morpho header, I2C2_SCL)
 *   PB9 (Arduino D14, I2C1_SDA) to PB11 (Arduino A4, I2C2_SDA)
 * All four pins have the internal pull-up on (about 40 kOhm each, two in parallel per line): enough
 * for 100 kHz on short jumpers; real buses need external 2.2..4.7 kOhm pull-ups.
 * Clock: both kernel clocks PCLK = 16 MHz (reset selection), TIMINGR 0x30420F13 for 100 kHz (RM0444
 * Table 173); the target uses its SDADEL / SCLDEL too.
 * Shows: the target sequence of the driver (I2C_TargetInit, I2C_TargetPollAddress,
 * I2C_TargetAckAddress, I2C_TargetTryRead / I2C_TargetTryWrite, I2C_StopDetected / I2C_ClearStop),
 * a stale TXDR flushed before a read address is acknowledged, the controller's NACK of the last
 * byte seen by the target as NACKF (cleared with I2C_ClearErrorFlags), AUTOEND transfers on the
 * controller side, and one time bound per transfer (a missing wire ends as a reported error, not
 * a hang). */
#include "ex_board.h"

#define I2C_TIMINGR_100K_16MHZ 0x30420F13UL
#define TARGET_ADDRESS 0x3AU
#define LEN 4U
#define XFER_TIMEOUT_MS 20U /* 5 bytes at 100 kHz = 0.5 ms */

typedef struct
{
    uint8_t buf[LEN];
    uint32_t count;
    uint8_t phase; /* target: 0 wait address, 1 data, 2 wait STOP, 3 done; controller: 0/1/2 */
} Side;

static void I2cPins(void)
{
    GPIO_InitTypeDef pin;

    EX_CHECK(RCC_GpioClockEnable(GPIOB));
    GPIO_StructInit(&pin);
    pin.pins = (1UL << 8U) | (1UL << 9U) | (1UL << 10U) | (1UL << 11U);
    pin.mode = (uint32_t)GPIO_MODE_AF;
    pin.output_type = (uint32_t)GPIO_OUTPUT_OPEN_DRAIN; /* I2C is open drain */
    pin.speed = (uint32_t)GPIO_SPEED_LOW;
    pin.pull = (uint32_t)GPIO_PULL_UP;
    pin.alternate = 6U; /* AF6 = I2C1 on PB8 / PB9, I2C2 on PB10 / PB11 */
    EX_CHECK(GPIO_Init(GPIOB, &pin));
}

/* Unexpected bus event: print the flags of both instances and stop (no silent retry). */
static void BusError(const char *where, uint32_t line)
{
    uint32_t e1 = 0U;
    uint32_t e2 = 0U;

    EX_CHECK(I2C_GetErrors(I2C1, &e1));
    EX_CHECK(I2C_GetErrors(I2C2, &e2));
    Ex_Print(where);
    Ex_Print(": I2C1 flags ");
    Ex_PrintHex(e1);
    Ex_Print(", I2C2 flags ");
    Ex_PrintHex(e2);
    Ex_Print(" (NACKF 0x10, BERR 0x100, ARLO 0x200; check the two wires)\r\n");
    Ex_Fatal(SPL_ERR_HW, line);
}

/* Target side, one step. Returns 1 when its part of the transfer is finished. */
static uint8_t TargetStep(Side *t, uint8_t expect_read)
{
    uint8_t code = 0U;
    uint8_t reads = 0U;
    uint8_t stop = 0U;
    uint32_t errors = 0U;
    SPL_Status status;

    if (t->phase == 0U)
    {
        status = I2C_TargetPollAddress(I2C2, &code, &reads);
        if (status == SPL_OK)
        {
            if ((code != TARGET_ADDRESS) || (reads != expect_read))
            {
                BusError("target: unexpected address or direction", (uint32_t)__LINE__);
            }
            if (reads != 0U)
            {
                EX_CHECK(I2C_TargetFlushTx(I2C2)); /* no stale byte from an earlier transfer */
            }
            EX_CHECK(I2C_TargetAckAddress(I2C2)); /* ends the SCL stretch */
            t->phase = 1U;
        }
        else if (status != SPL_WOULD_BLOCK)
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
        else
        {
            /* no address match yet */
        }
    }
    else if (t->phase == 1U)
    {
        if (expect_read != 0U)
        {
            status = I2C_TargetTryWrite(I2C2, t->buf[t->count]);
        }
        else
        {
            status = I2C_TargetTryRead(I2C2, &t->buf[t->count]);
        }
        if (status == SPL_OK)
        {
            t->count++;
            if (t->count == LEN)
            {
                t->phase = 2U;
            }
        }
        else if (status == SPL_ERR_HW)
        {
            BusError("target: OVR / BERR", (uint32_t)__LINE__);
        }
        else if (status == SPL_ERR_STATE)
        {
            BusError("target: controller ended early (NACKF)", (uint32_t)__LINE__);
        }
        else if (status != SPL_WOULD_BLOCK)
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
        else
        {
            /* byte not yet received / TXDR still full */
        }
    }
    else if (t->phase == 2U)
    {
        /* A controller read ends with NACK on the last byte: NACKF is expected here and cleared
         * first, else I2C_StopDetected reports it as an error. This phase starts as soon as the
         * last byte is in TXDR, before it is on the wire, so the NACK can also arrive between
         * I2C_GetErrors and I2C_StopDetected: an ERR_HW with only that NACKF is not an error,
         * the next step clears it. */
        EX_CHECK(I2C_GetErrors(I2C2, &errors));
        if ((expect_read != 0U) && ((errors & I2C_ISR_NACKF) != 0U))
        {
            EX_CHECK(I2C_ClearErrorFlags(I2C2, I2C_ISR_NACKF));
        }
        status = I2C_StopDetected(I2C2, &stop);
        if (status == SPL_ERR_HW)
        {
            EX_CHECK(I2C_GetErrors(I2C2, &errors));
            if ((expect_read == 0U) || ((errors & I2C_ISR_ARLO) != 0U))
            {
                BusError("target: error before STOP", (uint32_t)__LINE__);
            }
            stop = 0U; /* the expected NACKF came just now */
        }
        else
        {
            EX_CHECK(status);
        }
        if (stop != 0U)
        {
            EX_CHECK(I2C_ClearStop(I2C2));
            t->phase = 3U;
        }
    }
    else
    {
        /* finished */
    }
    return (t->phase == 3U) ? 1U : 0U;
}

/* Controller side, one step. Returns 1 when the transfer (STOP included) is finished. */
static uint8_t ControllerStep(Side *c, uint8_t read)
{
    uint8_t stop = 0U;
    SPL_Status status;

    if (c->phase == 0U)
    {
        status = (read != 0U) ? I2C_TryRead(I2C1, &c->buf[c->count])
                              : I2C_TryWrite(I2C1, c->buf[c->count]);
        if (status == SPL_OK)
        {
            c->count++;
            if (c->count == LEN)
            {
                c->phase = 1U;
            }
        }
        else if (status == SPL_ERR_HW)
        {
            BusError("controller: NACK or arbitration lost", (uint32_t)__LINE__);
        }
        else if (status != SPL_WOULD_BLOCK)
        {
            Ex_Fatal(status, (uint32_t)__LINE__);
        }
        else
        {
            /* byte not yet done */
        }
    }
    else if (c->phase == 1U)
    {
        status = I2C_StopDetected(I2C1, &stop); /* AUTOEND: hardware sends the STOP */
        if (status == SPL_ERR_HW)
        {
            BusError("controller: error before STOP", (uint32_t)__LINE__);
        }
        EX_CHECK(status);
        if (stop != 0U)
        {
            EX_CHECK(I2C_ClearStop(I2C1));
            c->phase = 2U;
        }
    }
    else
    {
        /* finished */
    }
    return (c->phase == 2U) ? 1U : 0U;
}

/* One transfer with both sides served alternately, bounded in time. */
static void Transfer(Side *c, Side *t, uint8_t read)
{
    uint8_t c_done = 0U;
    uint8_t t_done = 0U;
    uint32_t t0;

    c->count = 0U;
    c->phase = 0U;
    t->count = 0U;
    t->phase = 0U;
    EX_WAIT(I2C_Start(I2C1, TARGET_ADDRESS, (uint8_t)LEN, read), 5U); /* BUSY: bus not free */

    t0 = Ex_Millis();
    while ((c_done == 0U) || (t_done == 0U))
    {
        c_done = ControllerStep(c, read);
        t_done = TargetStep(t, read);
        if (Ex_Expired(t0, XFER_TIMEOUT_MS) != 0U)
        {
            BusError("transfer timeout", (uint32_t)__LINE__);
        }
    }
}

static void PrintBytes(const char *label, const uint8_t *b)
{
    uint32_t i;

    Ex_Print(label);
    for (i = 0U; i < LEN; i++)
    {
        Ex_Print(" ");
        Ex_PrintHex(b[i]);
    }
    Ex_Print("\r\n");
}

int main(void)
{
    I2C_TargetConfigTypeDef target = {0};
    Side ctrl;
    Side tgt;
    uint32_t errors = 0U;
    uint32_t i;

    Ex_Init();
    Ex_Print("\r\nI2C_MasterSlave: I2C1 controller -> I2C2 target 0x3A, wire PB8-PB10, PB9-PB11"
             "\r\n");
    I2cPins();

    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_I2C1));
    EX_CHECK(RCC_EnablePeriphClock(RCC_PERIPH_I2C2));
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_I2C1, RCC_KSRC_PCLK)); /* also the reset value */
#if defined(SPL_G0_GROUP_0BX)
    EX_CHECK(RCC_SetKernelClock(RCC_KERNEL_I2C2, RCC_KSRC_PCLK)); /* selectable on G0Bx only */
#endif
    EX_CHECK(I2C_MasterInit(I2C1, I2C_TIMINGR_100K_16MHZ));

    target.timingr = I2C_TIMINGR_100K_16MHZ;
    target.own_address = TARGET_ADDRESS;
    target.addr10 = 0U;
    target.oa2_enable = 0U;
    target.general_call = 0U;
    target.no_stretch = 0U;   /* stretching is what lets one loop serve both sides */
    target.byte_control = 0U; /* the target accepts any number of bytes */
    target.wakeup = 0U;
    EX_CHECK(I2C_TargetInit(I2C2, &target));

    /* 1. controller writes 4 bytes */
    for (i = 0U; i < LEN; i++)
    {
        ctrl.buf[i] = (uint8_t)(0x10U * (i + 1U));
        tgt.buf[i] = 0U;
    }
    Transfer(&ctrl, &tgt, 0U);
    PrintBytes("target received:  ", tgt.buf);

    /* 2. controller reads 4 bytes: the target answers each received byte + 1 */
    for (i = 0U; i < LEN; i++)
    {
        tgt.buf[i] = (uint8_t)(tgt.buf[i] + 1U);
        ctrl.buf[i] = 0U;
    }
    Transfer(&ctrl, &tgt, 1U);
    PrintBytes("controller read:  ", ctrl.buf);

    for (i = 0U; i < LEN; i++)
    {
        if (ctrl.buf[i] != (uint8_t)((0x10U * (i + 1U)) + 1U))
        {
            errors++;
        }
    }
    Ex_Print((errors == 0U) ? "controller / target exchange OK\r\n"
                            : "controller / target exchange FAILED\r\n");

    for (;;)
    {
        Ex_LedToggle(); /* slow blink = OK, fast blink = failed */
        Ex_DelayMs((errors == 0U) ? 1000U : 100U);
    }
}
