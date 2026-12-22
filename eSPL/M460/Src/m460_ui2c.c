/* USCI0 as I2C master, see Inc/m460_ui2c.h and Docs/v0.1_UI2C_CONTRACT.md. */
#define SPL_LIBRARY_BUILD 1
#include "m460_ui2c.h"
#include "m460_priv.h"

#define UI2C_PROTOCOL 4U
#define UI2C_STANDARD_HZ 100000U
#define UI2C_CLOCK_MIN 2000000U       /* PCLK0, standard mode (TRM 6.22.5) */
#define UI2C_CLOCK_MIN_FAST 10000000U /* PCLK0, above 100 kHz (TRM 6.22.5) */
#define UI2C_HALF_BIT_MAX 1024U
#define UI2C_LINE_8_BITS ((uint32_t)8U << UI2C_LINECTL_DWIDTH_Pos)
#define UI2C_REQUESTS (UI2C_PROTCTL_STA_Msk | UI2C_PROTCTL_STO_Msk)
#define UI2C_EVENTS                                                                                \
    (UI2C_PROTSTS_STARIF_Msk | UI2C_PROTSTS_NACKIF_Msk | UI2C_PROTSTS_ARBLOIF_Msk |                \
     UI2C_PROTSTS_ERRIF_Msk | UI2C_PROTSTS_ACKIF_Msk)
#define UI2C_FLAGS (UI2C_EVENTS | UI2C_PROTSTS_STORIF_Msk | UI2C_PROTSTS_TOIF_Msk)
#define UI2C_INTERRUPTS                                                                            \
    (UI2C_PROTIEN_STARIEN_Msk | UI2C_PROTIEN_NACKIEN_Msk | UI2C_PROTIEN_ARBLOIEN_Msk |             \
     UI2C_PROTIEN_ERRIEN_Msk | UI2C_PROTIEN_ACKIEN_Msk)

/* The event the transfer waits for. */
#define UI2C_PHASE_NONE 0U /* an object of zeros: no transfer was started with it */
#define UI2C_PHASE_START 1U
#define UI2C_PHASE_WRITE_ADDRESS 2U
#define UI2C_PHASE_WRITE 3U
#define UI2C_PHASE_READ_ADDRESS 4U
#define UI2C_PHASE_READ 5U
#define UI2C_PHASE_RESTART 6U /* UI2C_MasterRestart, SCL is held low until then */

/* Instance and module clock. Pure. */
static SPL_Status UI2C_Check(const UI2C_T *ui2c)
{
    if (ui2c == UI2C0)
    {
        return ((CLK->APBCLK1 & CLK_APBCLK1_USCI0CKEN_Msk) != 0U) ? SPL_OK : SPL_ERR_STATE;
    }
    return SPL_ERR_PARAM;
}

/* PCLK0 clocks of half a bit for a bus clock at or below busHz, 0: the chip cannot make it. */
static uint32_t UI2C_HalfBit(uint32_t clockHz, uint32_t busHz)
{
    uint32_t half;

    if ((busHz == 0U) || (busHz > UI2C_BUS_HZ_MAX) ||
        (clockHz < ((busHz > UI2C_STANDARD_HZ) ? UI2C_CLOCK_MIN_FAST : UI2C_CLOCK_MIN)))
    {
        return 0U;
    }
    half = ((clockHz - 1U) / (2U * busHz)) + 1U; /* rounded up */
    if (half > UI2C_HALF_BIT_MAX)
    {
        half = 0U;
    }
    return half;
}

/* 1: an own request waits, or the bus is in use by any master: from START to STOP, own events
 * included. A flag alone is no sign: an edge at the pin setup sets STARIF too. */
static uint32_t UI2C_InUse(const UI2C_T *ui2c)
{
    uint32_t waits = ui2c->PROTCTL & UI2C_REQUESTS;

    waits |= ui2c->PROTSTS & UI2C_PROTSTS_ONBUSY_Msk;
    return (waits != 0U) ? 1U : 0U;
}

SPL_Status UI2C_StructInit(UI2C_InitTypeDef *cfg)
{
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    cfg->clockHz = 0U;
    cfg->busHz = 100000U;
    cfg->interrupt = 0U;
    return SPL_OK;
}

SPL_Status UI2C_Init(UI2C_T *ui2c, const UI2C_InitTypeDef *cfg)
{
    uint32_t half;
    uint32_t clock;

    M460_REQUIRE_OK(UI2C_Check(ui2c));
    SPL_REQUIRE(cfg != NULL, SPL_ERR_PARAM);
    half = UI2C_HalfBit(cfg->clockHz, cfg->busHz);
    if ((half == 0U) || (cfg->interrupt > 1U))
    {
        return SPL_ERR_PARAM; /* bus clock above the request, or another field */
    }
    if ((ui2c->CTL != 0U) && (ui2c->CTL != UI2C_PROTOCOL))
    {
        return SPL_ERR_STATE; /* the owner would lose its protocol */
    }
    clock = (half - 1U) << UI2C_BRGEN_CLKDIV_Pos;
    ui2c->CTL = 0U;            /* ends whatever the state machine does */
    ui2c->CTL = UI2C_PROTOCOL; /* first, as in the programming example of TRM 6.22.6 (HW-062) */
    ui2c->PROTIEN = 0U;
    ui2c->PROTCTL = 0U;
    ui2c->WKCTL = 0U;
    ui2c->DEVADDR0 = 0U;
    ui2c->DEVADDR1 = 0U;
    ui2c->ADDRMSK0 = 0U;
    ui2c->ADDRMSK1 = 0U;
    ui2c->TMCTL = 0U;
    ui2c->LINECTL = UI2C_LINE_8_BITS;
    ui2c->BRGEN = clock;
    ui2c->PROTCTL = UI2C_PROTCTL_PROTEN_Msk;
    if ((ui2c->CTL != UI2C_PROTOCOL) || (ui2c->LINECTL != UI2C_LINE_8_BITS) ||
        (ui2c->BRGEN != clock) || (ui2c->PROTCTL != UI2C_PROTCTL_PROTEN_Msk))
    {
        ui2c->PROTCTL = 0U;
        ui2c->CTL = 0U;
        return SPL_ERR_HW;
    }
    ui2c->PROTSTS = UI2C_FLAGS; /* write-1-to-clear */
    ui2c->PROTIEN = (cfg->interrupt != 0U) ? UI2C_INTERRUPTS : 0U;
    return SPL_OK;
}

SPL_Status UI2C_Disable(UI2C_T *ui2c)
{
    M460_REQUIRE_OK(UI2C_Check(ui2c));
    if (ui2c->CTL == UI2C_PROTOCOL)
    {
        if (UI2C_InUse(ui2c) != 0U)
        {
            return SPL_BUSY; /* the bus would stay occupied without a STOP */
        }
    }
    else if (ui2c->CTL != 0U)
    {
        return SPL_ERR_STATE; /* another protocol owns USCI0 */
    }
    else
    {
        /* already off */
    }
    ui2c->PROTIEN = 0U;
    ui2c->PROTCTL = 0U;
    ui2c->CTL = 0U;
    return SPL_OK;
}

SPL_Status UI2C_IsBusy(UI2C_T *ui2c, uint8_t *busy)
{
    M460_REQUIRE_OK(UI2C_Check(ui2c));
    SPL_REQUIRE(busy != NULL, SPL_ERR_PARAM);
    if (ui2c->CTL != UI2C_PROTOCOL)
    {
        return SPL_ERR_STATE; /* UI2C_Init missing or failed, or another protocol */
    }
    *busy = (uint8_t)UI2C_InUse(ui2c);
    return SPL_OK;
}

SPL_Status UI2C_MasterStart(UI2C_T *ui2c, UI2C_TransferTypeDef *transfer)
{
    M460_REQUIRE_OK(UI2C_Check(ui2c));
    SPL_REQUIRE(transfer != NULL, SPL_ERR_PARAM);
    SPL_REQUIRE((transfer->txLength == 0U) || (transfer->tx != NULL), SPL_ERR_PARAM);
    SPL_REQUIRE((transfer->rxLength == 0U) || (transfer->rx != NULL), SPL_ERR_PARAM);
    if ((transfer->address < UI2C_ADDRESS_MIN) || (transfer->address > UI2C_ADDRESS_MAX))
    {
        return SPL_ERR_PARAM; /* reserved, or the shifted notation: another slave would answer */
    }
    if (ui2c->CTL != UI2C_PROTOCOL)
    {
        return SPL_ERR_STATE; /* the START would never come, or another protocol is disturbed */
    }
    if (UI2C_InUse(ui2c) != 0U)
    {
        return SPL_BUSY; /* own transfer or another master */
    }
    /* old flags first: the interrupt handler must not take one of them for the new START */
    ui2c->PROTSTS = UI2C_FLAGS; /* write-1-to-clear */
    (void)ui2c->PROTSTS;
    transfer->txDone = 0U;
    transfer->rxDone = 0U;
    transfer->phase = UI2C_PHASE_START;
    transfer->result = UI2C_RESULT_RUNNING;
    __DMB(); /* the interrupt handler must see the new transfer */
    /* PTRG: after a STOP the chip waits for it, STA alone is kept back */
    ui2c->PROTCTL = UI2C_PROTCTL_PROTEN_Msk | UI2C_PROTCTL_PTRG_Msk | UI2C_PROTCTL_STA_Msk;
    return SPL_OK;
}

/* Answer to START, ACK or NACK (nack = 1): bits for UI2C_PROTCTL. Sets result and phase. */
static uint32_t UI2C_Serve(UI2C_T *ui2c, UI2C_TransferTypeDef *t, uint32_t nack)
{
    uint32_t left = t->rxLength - t->rxDone; /* rxDone <= rxLength always */
    uint32_t read;
    uint32_t next = 0U; /* 1: the writing part goes on */
    uint32_t bits = 0U;

    switch (t->phase)
    {
    case UI2C_PHASE_START:
        read = ((t->txDone == t->txLength) && (left != 0U)) ? 1U : 0U;
        ui2c->TXDAT = (t->address << 1) | read;
        t->phase = (read != 0U) ? UI2C_PHASE_READ_ADDRESS : UI2C_PHASE_WRITE_ADDRESS;
        break;
    case UI2C_PHASE_WRITE_ADDRESS:
    case UI2C_PHASE_READ_ADDRESS:
        if (nack != 0U)
        {
            t->result = UI2C_RESULT_NACK_ADDRESS;
        }
        else if (t->phase == UI2C_PHASE_WRITE_ADDRESS)
        {
            next = 1U;
        }
        else
        {
            bits = (left > 1U) ? UI2C_PROTCTL_AA_Msk : 0U; /* the only byte is not acknowledged */
            t->phase = UI2C_PHASE_READ;
        }
        break;
    case UI2C_PHASE_WRITE:
        if (nack != 0U)
        {
            t->result = UI2C_RESULT_NACK_DATA;
        }
        else
        {
            t->txDone++;
            next = 1U;
        }
        break;
    case UI2C_PHASE_READ: /* left is not 0 */
        if ((left == 1U) != (nack != 0U))
        {
            t->result = UI2C_RESULT_UNEXPECTED; /* would pass the end of rx */
        }
        else
        {
            t->rx[t->rxDone] = (uint8_t)ui2c->RXDAT;
            __DMB(); /* the byte is in memory before the count and the result tell of it */
            t->rxDone++;
            bits = (left > 2U) ? UI2C_PROTCTL_AA_Msk : 0U; /* last byte: no acknowledge */
            t->result = (left == 1U) ? UI2C_RESULT_DONE : UI2C_RESULT_RUNNING;
        }
        break;
    default: /* no event may come in the phase RESTART; or the object was overwritten */
        t->result = UI2C_RESULT_UNEXPECTED;
        break;
    }
    if (next == 0U)
    {
        return bits;
    }
    if (t->txDone < t->txLength)
    {
        ui2c->TXDAT = t->tx[t->txDone];
        t->phase = UI2C_PHASE_WRITE;
    }
    else if (left != 0U)
    {
        t->phase = UI2C_PHASE_RESTART; /* the bus is not given up */
    }
    else
    {
        t->result = UI2C_RESULT_DONE;
    }
    return bits;
}

/* What a running transfer waits for: the chip, or the caller (UI2C_MasterRestart). Pure. */
static SPL_Status UI2C_Waiting(const UI2C_TransferTypeDef *t)
{
    return ((t->result == UI2C_RESULT_RUNNING) && (t->phase == UI2C_PHASE_RESTART))
               ? SPL_WOULD_BLOCK
               : SPL_BUSY;
}

SPL_Status UI2C_MasterRestart(UI2C_T *ui2c, UI2C_TransferTypeDef *transfer)
{
    M460_REQUIRE_OK(UI2C_Check(ui2c));
    SPL_REQUIRE(transfer != NULL, SPL_ERR_PARAM);
    if ((ui2c->CTL != UI2C_PROTOCOL) || (UI2C_Waiting(transfer) == SPL_BUSY))
    {
        return SPL_ERR_STATE; /* a START here would cut a byte */
    }
    transfer->phase = UI2C_PHASE_START;
    __DMB(); /* the interrupt handler must see the new phase */
    ui2c->PROTCTL = UI2C_PROTCTL_PROTEN_Msk | UI2C_PROTCTL_PTRG_Msk | UI2C_PROTCTL_STA_Msk;
    return SPL_OK;
}

SPL_Status UI2C_MasterStep(UI2C_T *ui2c, UI2C_TransferTypeDef *transfer)
{
    uint32_t events;
    uint32_t bits = 0U;
    uint32_t started;

    M460_REQUIRE_OK(UI2C_Check(ui2c));
    SPL_REQUIRE(transfer != NULL, SPL_ERR_PARAM);
    if (ui2c->CTL != UI2C_PROTOCOL)
    {
        return SPL_ERR_STATE; /* no event will come, or the flags belong to another protocol */
    }
    events = ui2c->PROTSTS & UI2C_EVENTS;
    if ((transfer->result == UI2C_RESULT_RUNNING) && (transfer->phase != UI2C_PHASE_NONE))
    {
        if (events == 0U)
        {
            return UI2C_Waiting(transfer); /* no event */
        }
        ui2c->PROTSTS = events; /* write-1-to-clear; the bus waits for PTRG */
        started = ((events & UI2C_PROTSTS_STARIF_Msk) != 0U) ? 1U : 0U;
        if ((events & UI2C_PROTSTS_ARBLOIF_Msk) != 0U)
        {
            transfer->result = UI2C_RESULT_ARBITRATION;
        }
        else if ((events & UI2C_PROTSTS_ERRIF_Msk) != 0U)
        {
            transfer->result = UI2C_RESULT_BUS_ERROR;
        }
        else if ((started != 0U) != (transfer->phase == UI2C_PHASE_START))
        {
            transfer->result = UI2C_RESULT_UNEXPECTED;
        }
        else
        {
            bits = UI2C_Serve(ui2c, transfer, ((events & UI2C_PROTSTS_NACKIF_Msk) != 0U) ? 1U : 0U);
        }
        if ((transfer->result != UI2C_RESULT_RUNNING) &&
            (transfer->result != UI2C_RESULT_ARBITRATION))
        {
            bits = UI2C_PROTCTL_STO_Msk;
        }
        if (UI2C_Waiting(transfer) == SPL_BUSY) /* else no PTRG: SCL stays low */
        {
            ui2c->PROTCTL =
                UI2C_PROTCTL_PROTEN_Msk | UI2C_PROTCTL_PTRG_Msk | bits; /* next action */
        }
        (void)ui2c->PROTSTS; /* read-back: the clear has reached the register (METHOD 1.7) */
        if (transfer->result == UI2C_RESULT_RUNNING)
        {
            return UI2C_Waiting(transfer);
        }
    }
    else if (events != 0U)
    {
        ui2c->PROTSTS = events; /* not of this transfer; else the interrupt comes again at once */
        if ((events & UI2C_PROTSTS_ARBLOIF_Msk) != 0U)
        {
            /* lost while the STOP was on its way: only PTRG releases the bus (TRM 6.22.5) */
            ui2c->PROTCTL = UI2C_PROTCTL_PROTEN_Msk | UI2C_PROTCTL_PTRG_Msk;
        }
        else if ((events & UI2C_PROTSTS_ERRIF_Msk) != 0U)
        {
            /* the port goes on after PTRG only (TRM PTRG); a STOP not sent yet stays requested */
            ui2c->PROTCTL = (ui2c->PROTCTL & UI2C_PROTCTL_STO_Msk) | UI2C_PROTCTL_PROTEN_Msk |
                            UI2C_PROTCTL_PTRG_Msk;
        }
        else
        {
            /* late START or acknowledge flag: only cleared (OPEN-UI2C-3) */
        }
        (void)ui2c->PROTSTS;
    }
    else
    {
        /* finished, nothing waits */
    }
    if (transfer->result == UI2C_RESULT_RUNNING)
    {
        return SPL_ERR_STATE; /* UI2C_MasterStart missing */
    }
    return (transfer->result == UI2C_RESULT_DONE) ? SPL_OK : SPL_ERR_HW;
}
